/**
 * @file AuthService.cpp
 * @brief 用户名、密码、角色和内存会话。审计走 Security 日志，正文里没有口令。
 */

#include "simauth/AuthService.h"

#include "Sha256.h"
#include "simauth/FileAccountStore.h"
#include "simlogger/SimLogger.h"

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <random>
#include <vector>

namespace simauth {
namespace {

/** 当前墙钟毫秒。锁定和会话过期都用它，不用仿真时间。 */
int64_t nowMs() {
    const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
}

/** 取一段随机字节。random_device 失败时用时间掺一个计数，避免登录完全不可用。 */
std::string randomBytes(std::size_t n) {
    std::string out;
    out.resize(n);
    try {
        std::random_device rd;
        for (std::size_t i = 0; i < n; ++i) {
            out[i] = static_cast<char>(rd() & 0xff);
        }
        return out;
    } catch (...) {
        static uint32_t seq = 1;
        uint64_t mix = static_cast<uint64_t>(nowMs()) ^ (static_cast<uint64_t>(++seq) << 17);
        for (std::size_t i = 0; i < n; ++i) {
            mix = mix * 6364136223846793005ull + 1ull;
            out[i] = static_cast<char>((mix >> 33) & 0xff);
        }
        return out;
    }
}

/** 等长字符串按字节异或比较，避免口令摘要在第一个不同字节就返回。 */
bool sameText(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    }
    return diff == 0;
}

struct Session {
    std::string id;          // 交给调用方的会话号
    std::string login;       // 登录名
    Role role;               // 登录当时的角色
    int64_t expireMs;        // 过期墙钟
};

}  // namespace

class AuthService::Impl {
public:  // 外层 AuthService 要读写这些字段
    Impl() : enabled(false), sessionTtlMs(8 * 3600 * 1000) {}

    AuthConfig config;                              // 最近一次 configure
    bool enabled;                                   // 是否强制检查会话
    int64_t sessionTtlMs;                           // 会话毫秒
    std::unique_ptr<IAccountStore> store;           // 文件或以后的数据库
    std::map<std::string, Session> sessions;        // 会话号 → 会话，只在内存
    std::string activeSession;                      // 宿主当前用来做控制的会话
    std::string lastError;                          // 最近失败，不含口令
    std::mutex mu;                                  // 保护上面这些字段

    /** 认证关闭，或库还是空的，允许操作。否则当前会话必须是未过期的管理员。 */
    bool allowManage(std::string *error);
    /** 丢掉某个登录名的全部内存会话。若当前会话也是他，一并清掉。 */
    void dropLogin(const std::string &loginName);
};

bool AuthService::Impl::allowManage(std::string *error) {
    if (!enabled || !store || store->userCount() == 0) {
        return true;
    }
    std::map<std::string, Session>::iterator it = sessions.find(activeSession);
    if (it == sessions.end() || it->second.expireMs <= nowMs() ||
        !roleAllows(it->second.role, Action::ManageUsers)) {
        if (error) {
            *error = "没有管理用户的权限";
        }
        return false;
    }
    return true;
}

void AuthService::Impl::dropLogin(const std::string &loginName) {
    std::map<std::string, Session>::iterator it = sessions.begin();
    while (it != sessions.end()) {
        if (it->second.login == loginName) {
            if (activeSession == it->first) {
                activeSession.clear();
            }
            it = sessions.erase(it);
        } else {
            ++it;
        }
    }
}

/** 改完或删完之后，至少还要留下一个启用的管理员。原来就没有时不拦。 */
bool keepsEnabledAdmin(IAccountStore *store, const std::string &loginName, bool removing,
                       bool staysEnabledAdmin) {
    std::vector<UserRecord> all;
    if (!store || !store->list(&all)) {
        return false;
    }
    int before = 0;
    int after = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool adminNow = all[i].role == Role::Admin && all[i].enabled;
        if (adminNow) {
            ++before;
        }
        if (all[i].login == loginName) {
            if (!removing && staysEnabledAdmin) {
                ++after;
            }
        } else if (adminNow) {
            ++after;
        }
    }
    return before < 1 || after >= 1;
}

UserInfo toInfo(const UserRecord &user) {
    UserInfo info;
    info.login = user.login;
    info.role = user.role;
    info.enabled = user.enabled;
    return info;
}

AuthService::AuthService() : impl_(new Impl()) {}

AuthService::~AuthService() {
    delete impl_;
    impl_ = 0;
}

AuthService &AuthService::instance() {
    static AuthService service;                     // 进程内一份，跟 logger 一样
    return service;
}

void AuthService::configure(const AuthConfig &config) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->config = config;
    impl_->enabled = config.enabled;
    impl_->sessionTtlMs = config.sessionTtlMs < 0 ? 0 : config.sessionTtlMs;
    if (!impl_->store) {                            // 没人换后端时用配置里的文件
        impl_->store.reset(new FileAccountStore(config.userFile));
    }
    if (!impl_->store->load()) {
        impl_->lastError = impl_->store->lastError();
    } else {
        impl_->lastError.clear();
    }
}

void AuthService::setAccountStore(std::unique_ptr<IAccountStore> store) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!store) {
        return;
    }
    impl_->store = std::move(store);
    if (!impl_->store->load()) {
        impl_->lastError = impl_->store->lastError();
    }
}

IAccountStore *AuthService::accountStore() {
    return impl_->store.get();
}

bool AuthService::addUser(const std::string &loginName, const std::string &password, Role role) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->store) {
        impl_->lastError = "还没有账号存储";
        return false;
    }
    if (loginName.empty() || password.empty()) {
        impl_->lastError = "登录名和口令不能为空";
        return false;
    }
    const int count = impl_->store->userCount();
    if (!impl_->allowManage(&impl_->lastError)) {   // 已有用户且认证开启时，只有管理员能再加
        SIM_WARN(simlogger::LogCategory::Security) << "拒绝新增用户 user=" << loginName;
        return false;
    }
    if (count == 0 && role != Role::Admin) {        // 第一个用户必须是管理员，否则没人能再管账号
        impl_->lastError = "第一个用户必须是管理员";
        return false;
    }
    UserRecord existing;
    if (impl_->store->find(loginName, &existing)) {
        impl_->lastError = "用户已存在";
        return false;
    }
    UserRecord user;
    user.login = loginName;
    user.password = password;
    user.role = role;
    user.enabled = true;
    if (!impl_->store->upsert(user) || !impl_->store->save()) {
        impl_->lastError = impl_->store->lastError();
        return false;
    }
    impl_->lastError.clear();
    SIM_INFO(simlogger::LogCategory::Security) << "新增用户 user=" << loginName
                                               << " role=" << roleName(role);
    return true;
}

bool AuthService::findUser(const std::string &loginName, UserInfo *out) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!out) {
        impl_->lastError = "没有接收查询结果的位置";
        return false;
    }
    if (!impl_->store) {
        impl_->lastError = "还没有账号存储";
        return false;
    }
    if (!impl_->allowManage(&impl_->lastError)) {
        return false;
    }
    UserRecord user;
    if (!impl_->store->find(loginName, &user)) {
        impl_->lastError = "没有这个用户";
        return false;
    }
    *out = toInfo(user);
    impl_->lastError.clear();
    return true;
}

bool AuthService::listUsers(std::vector<UserInfo> *out) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!out) {
        impl_->lastError = "没有接收查询结果的位置";
        return false;
    }
    if (!impl_->store) {
        impl_->lastError = "还没有账号存储";
        return false;
    }
    if (!impl_->allowManage(&impl_->lastError)) {
        return false;
    }
    std::vector<UserRecord> all;
    if (!impl_->store->list(&all)) {
        impl_->lastError = impl_->store->lastError();
        return false;
    }
    out->clear();
    for (std::size_t i = 0; i < all.size(); ++i) {
        out->push_back(toInfo(all[i]));
    }
    impl_->lastError.clear();
    return true;
}

bool AuthService::updateUser(const std::string &loginName, const UserPatch &patch) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->store) {
        impl_->lastError = "还没有账号存储";
        return false;
    }
    if (!impl_->allowManage(&impl_->lastError)) {
        SIM_WARN(simlogger::LogCategory::Security) << "拒绝修改用户 user=" << loginName;
        return false;
    }
    if (!patch.setPassword && !patch.setRole && !patch.setEnabled) {
        impl_->lastError = "没有要修改的内容";
        return false;
    }
    if (patch.setPassword && patch.password.empty()) {
        impl_->lastError = "登录名和口令不能为空";
        return false;
    }
    UserRecord user;
    if (!impl_->store->find(loginName, &user)) {
        impl_->lastError = "没有这个用户";
        return false;
    }
    const bool passwordChanged = patch.setPassword;
    const bool roleChanged = patch.setRole && patch.role != user.role;
    const bool enabledChanged = patch.setEnabled && patch.enabled != user.enabled;
    if (patch.setPassword) {
        user.password = patch.password;
    }
    if (patch.setRole) {
        user.role = patch.role;
    }
    if (patch.setEnabled) {
        user.enabled = patch.enabled;
    }
    const bool staysAdmin = user.role == Role::Admin && user.enabled;
    if (!keepsEnabledAdmin(impl_->store.get(), loginName, false, staysAdmin)) {
        impl_->lastError = "不能取消最后一个管理员";
        return false;
    }
    if (!impl_->store->upsert(user) || !impl_->store->save()) {
        impl_->lastError = impl_->store->lastError();
        return false;
    }
    if (passwordChanged || roleChanged || enabledChanged) {
        impl_->dropLogin(loginName);                 // 旧会话不再代表改完后的账号
    }
    impl_->lastError.clear();
    SIM_INFO(simlogger::LogCategory::Security) << "修改用户 user=" << loginName
                                               << " role=" << roleName(user.role)
                                               << " enabled=" << (user.enabled ? 1 : 0);
    return true;
}

bool AuthService::removeUser(const std::string &loginName) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->store) {
        impl_->lastError = "还没有账号存储";
        return false;
    }
    if (!impl_->allowManage(&impl_->lastError)) {
        SIM_WARN(simlogger::LogCategory::Security) << "拒绝删除用户 user=" << loginName;
        return false;
    }
    UserRecord user;
    if (!impl_->store->find(loginName, &user)) {
        impl_->lastError = "没有这个用户";
        return false;
    }
    if (!keepsEnabledAdmin(impl_->store.get(), loginName, true, false)) {
        impl_->lastError = "不能删除最后一个管理员";
        return false;
    }
    if (!impl_->store->remove(loginName) || !impl_->store->save()) {
        impl_->lastError = impl_->store->lastError();
        return false;
    }
    impl_->dropLogin(loginName);
    impl_->lastError.clear();
    SIM_INFO(simlogger::LogCategory::Security) << "删除用户 user=" << loginName;
    return true;
}

std::string AuthService::login(const std::string &loginName, const std::string &password) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->store) {
        impl_->lastError = "还没有账号存储";
        return std::string();
    }
    UserRecord user;
    if (!impl_->store->find(loginName, &user)) {
        impl_->lastError = "登录失败";              // 不区分“没有这个人”和“口令错”
        SIM_WARN(simlogger::LogCategory::Security) << "登录失败 user=" << loginName;
        return std::string();
    }
    const int64_t now = nowMs();
    if (!user.enabled) {
        impl_->lastError = "账号已停用";
        SIM_WARN(simlogger::LogCategory::Security) << "登录失败 user=" << loginName << " 原因=停用";
        return std::string();
    }
    if (!sameText(user.password, password)) {
        impl_->lastError = "登录失败";
        SIM_WARN(simlogger::LogCategory::Security) << "登录失败 user=" << loginName;
        return std::string();
    }
    Session session;
    const std::string raw = randomBytes(16);
    session.id = toHex(reinterpret_cast<const unsigned char *>(raw.data()), raw.size());
    session.login = user.login;
    session.role = user.role;
    session.expireMs = now + impl_->sessionTtlMs;
    impl_->sessions[session.id] = session;
    impl_->lastError.clear();
    SIM_INFO(simlogger::LogCategory::Security)
        << "登录成功 user=" << user.login << " role=" << roleName(user.role);
    return session.id;
}

void AuthService::logout(const std::string &sessionId) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::map<std::string, Session>::iterator it = impl_->sessions.find(sessionId);
    if (it != impl_->sessions.end()) {
        SIM_INFO(simlogger::LogCategory::Security) << "退出登录 user=" << it->second.login;
        impl_->sessions.erase(it);
    }
    if (impl_->activeSession == sessionId) {
        impl_->activeSession.clear();
    }
}

void AuthService::setActiveSession(const std::string &sessionId) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->activeSession = sessionId;
}

void AuthService::clearActiveSession() {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->activeSession.clear();
}

bool AuthService::allow(const std::string &sessionId, Action action) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!impl_->enabled) {                           // 默认关闭：不挡现有演示
        return true;
    }
    std::map<std::string, Session>::iterator it = impl_->sessions.find(sessionId);
    if (it == impl_->sessions.end() || it->second.expireMs <= nowMs()) {
        impl_->lastError = "会话无效或已过期";
        SIM_WARN(simlogger::LogCategory::Security) << "权限拒绝 原因=会话无效";
        return false;
    }
    if (!roleAllows(it->second.role, action)) {
        impl_->lastError = "权限不足";
        SIM_WARN(simlogger::LogCategory::Security)
            << "权限拒绝 user=" << it->second.login << " role=" << roleName(it->second.role);
        return false;
    }
    impl_->lastError.clear();
    return true;
}

bool AuthService::allowActive(Action action) {
    std::string sessionId;
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        if (!impl_->enabled) {
            return true;
        }
        sessionId = impl_->activeSession;
    }
    return allow(sessionId, action);                 // allow 自己再加锁；上面的锁已经放开
}

bool AuthService::enabled() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->enabled;
}

std::string AuthService::lastError() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->lastError;
}

}  // namespace simauth
