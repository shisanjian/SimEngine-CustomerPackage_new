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
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <vector>

namespace simauth {
namespace {

/** @brief 当前墙钟毫秒。锁定和会话过期都用它，不用仿真时间。 */
int64_t nowMs() {
    const std::chrono::system_clock::time_point now = std::chrono::system_clock::now();
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count());
}

/** @brief 取一段随机字节。random_device 失败时用时间掺一个计数，避免登录完全不可用。 */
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

const int kPbkdf2Iterations = 100000;          // 和登录库同一档慢哈希，避免一次 SHA-256 就能穷举
const int kPbkdf2IterationCap = 1000000;        // 防止文件里写一个极大迭代次数把登录卡住
const char kHashPrefix[] = "pbkdf2-sha256$";

/** @brief 等长字符串按字节异或比较，避免口令摘要在第一个不同字节就返回。 */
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

/** @brief HMAC-SHA256。密钥长于 64 字节时先做一次摘要，和 RFC 2104 一致。 */
void hmacSha256(const std::string &key, const unsigned char *msg, std::size_t msgLen,
                unsigned char out[32]) {
    unsigned char blockKey[64];
    std::memset(blockKey, 0, sizeof(blockKey));
    if (key.size() > 64) {
        sha256(reinterpret_cast<const unsigned char *>(key.data()), key.size(), blockKey);
    } else if (!key.empty()) {
        std::memcpy(blockKey, key.data(), key.size());
    }
    unsigned char ipad[64];
    unsigned char opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = static_cast<unsigned char>(blockKey[i] ^ 0x36);
        opad[i] = static_cast<unsigned char>(blockKey[i] ^ 0x5c);
    }
    std::string inner(reinterpret_cast<const char *>(ipad), 64);
    if (msg && msgLen > 0) {
        inner.append(reinterpret_cast<const char *>(msg), msgLen);
    }
    unsigned char innerHash[32];
    sha256(reinterpret_cast<const unsigned char *>(inner.data()), inner.size(), innerHash);
    std::string outer(reinterpret_cast<const char *>(opad), 64);
    outer.append(reinterpret_cast<const char *>(innerHash), 32);
    sha256(reinterpret_cast<const unsigned char *>(outer.data()), outer.size(), out);
}

/** @brief PBKDF2-HMAC-SHA256，输出 32 字节。块号固定为 1。 */
void pbkdf2Sha256(const std::string &password, const std::string &salt, int iterations,
                  unsigned char out[32]) {
    std::string first = salt;
    first.push_back(0);
    first.push_back(0);
    first.push_back(0);
    first.push_back(1);                              // 大端块号 1
    unsigned char u[32];
    hmacSha256(password, reinterpret_cast<const unsigned char *>(first.data()), first.size(), u);
    unsigned char mixed[32];
    std::memcpy(mixed, u, 32);
    for (int i = 1; i < iterations; ++i) {
        hmacSha256(password, u, 32, u);
        for (int b = 0; b < 32; ++b) {
            mixed[b] = static_cast<unsigned char>(mixed[b] ^ u[b]);
        }
    }
    std::memcpy(out, mixed, 32);
}

/** @brief 做成可写入 users.json 的一行。盐每次随机，相同口令也不会得到相同字段。 */
std::string sealPassword(const std::string &password) {
    const std::string salt = randomBytes(16);
    unsigned char hash[32];
    pbkdf2Sha256(password, salt, kPbkdf2Iterations, hash);
    return std::string(kHashPrefix) + std::to_string(kPbkdf2Iterations) + "$" +
           toHex(reinterpret_cast<const unsigned char *>(salt.data()), salt.size()) + "$" +
           toHex(hash, 32);
}

/** @brief 用户不存在或还是旧原文时也算一次慢哈希，避免靠快慢判断账号在不在。 */
void burnPassword(const std::string &password) {
    static const char kSalt[16] = {'s', 'i', 'm', 'a', 'u', 't', 'h', '-',
                                   'b', 'u', 'r', 'n', '-', 's', 'a', 'l'};
    unsigned char out[32];
    pbkdf2Sha256(password, std::string(kSalt, 16), kPbkdf2Iterations, out);
}

/**
 * @brief 认出 pbkdf2-sha256$迭代$盐$哈希。盐 16 字节，哈希 32 字节。
 * 迭代次数异常时返回 false，调用方再走一次固定消耗。
 */
bool parseSealed(const std::string &stored, int *iterations, std::string *salt, std::string *hash) {
    const std::string prefix(kHashPrefix);
    if (!iterations || !salt || !hash || stored.size() <= prefix.size() ||
        stored.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    const std::string rest = stored.substr(prefix.size());
    const std::string::size_type first = rest.find('$');
    const std::string::size_type second = first == std::string::npos ? std::string::npos
                                                                      : rest.find('$', first + 1);
    if (first == std::string::npos || second == std::string::npos) {
        return false;
    }
    int value = 0;
    for (std::size_t i = 0; i < first; ++i) {
        const char c = rest[i];
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10 + (c - '0');
        if (value > kPbkdf2IterationCap) {
            return false;
        }
    }
    if (value < 1) {
        return false;
    }
    if (!fromHex(rest.substr(first + 1, second - first - 1), salt) || salt->size() != 16) {
        return false;
    }
    if (!fromHex(rest.substr(second + 1), hash) || hash->size() != 32) {
        return false;
    }
    *iterations = value;
    return true;
}

/**
 * @brief 核对口令。新文件比对哈希。旧文件仍接受原文，核对成功时把 *upgrade 设成哈希。
 * @return 口令正确返回 true。停用与否由调用方另判。
 */
bool passwordAccepted(const std::string &stored, const std::string &password, std::string *upgrade) {
    int iterations = 0;
    std::string salt;
    std::string hash;
    if (stored.compare(0, std::strlen(kHashPrefix), kHashPrefix) == 0) {
        if (!parseSealed(stored, &iterations, &salt, &hash)) {
            burnPassword(password);
            return false;
        }
        unsigned char got[32];
        pbkdf2Sha256(password, salt, iterations, got);
        return sameText(hash, std::string(reinterpret_cast<const char *>(got), 32));
    }
    burnPassword(password);
    if (!sameText(stored, password)) {
        return false;
    }
    if (upgrade) {
        *upgrade = sealPassword(password);
    }
    return true;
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

    /** @brief 认证关闭，或库还是空的，允许操作。否则当前会话必须是未过期的管理员。 */
    bool allowManage(std::string *error);
    /** @brief 丢掉某个登录名的全部内存会话。若当前会话也是他，一并清掉。 */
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

/** @brief 改完或删完之后，至少还要留下一个启用的管理员。原来就没有时不拦。 */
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
    user.password = sealPassword(password);          // 落盘的是盐和哈希，不是口令原文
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
        user.password = sealPassword(patch.password);  // 修改口令同样只写哈希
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
        burnPassword(password);                      // 没有这个账号也做一次慢哈希
        impl_->lastError = "登录失败";              // 不区分“没有这个人”和“口令错”
        SIM_WARN(simlogger::LogCategory::Security) << "登录失败 user=" << loginName;
        return std::string();
    }
    std::string upgraded;
    const bool matched = passwordAccepted(user.password, password, &upgraded);
    if (matched && !upgraded.empty()) {
        user.password = upgraded;                    // 旧的口令原文核对通过后改写成哈希
        impl_->store->upsert(user);
        impl_->store->save();
    }
    const int64_t now = nowMs();
    if (!user.enabled || !matched) {
        impl_->lastError = "登录失败";              // 停用、口令错、账号不存在都是这一句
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
