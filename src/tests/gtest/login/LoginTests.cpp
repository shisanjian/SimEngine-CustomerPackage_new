/**
 * @file LoginTests.cpp
 * @brief 验收协议 1.6 用户登录。
 *
 * 登录有两套实现，本文件都测：
 *   simlogin::MemoryAccountStore  口令加独立盐再做慢哈希，失败都说「登录失败」
 *   simauth::AuthService          会话和受保护操作；users.json 保存带盐的慢哈希
 * 跨网络的用户名和口令走 simsession 的 AES-GCM，报文里不应出现口令原文。
 */

#include "LoggerGuard.h"
#include "TestFs.h"                         // 临时目录和读文件
#include "simauth/AuthService.h"            // 会话、登录、受保护操作
#include "simauth/FileAccountStore.h"       // 把用户写到 users.json
#include "simlogger/SimLogger.h"
#include "simlogger/sinks/ILogSink.h"       // 自己做一个接收器，抓住日志正文
#include "simlogin/AccountStore.h"          // 带盐哈希的内存账号库
#include "simsession/DisplaySession.h"      // 显控一侧的加密会话
#include "simsession/HostSession.h"         // 宿主一侧的加密会话

#include <gtest/gtest.h>

#include <chrono>
#include <memory>   // 日志接收器放在 shared_ptr 里交给日志库
#include <string>
#include <thread>   // 用睡眠等会话超时
#include <vector>

namespace {

/** @brief 测试用口令。断言会检查它没有出现在日志、错误原因和报文里。 */
const char *kPassword = "AccPlain-77-zz";

/**
 * @brief 把格式化后的日志行收进内存，不依赖读日志文件。
 */
class CaptureSink : public simlogger::ILogSink {
public:
    /**
     * @brief 收到一条日志就追加到 text。
     * @param formatted 已经排好版的一行，不含结尾换行。
     */
    void write(const simlogger::LogRecord &, const std::string &formatted) override {
        text.append(formatted);     // 保存正文
        text.push_back('\n');        // 每条后面加换行，方便整段搜索
    }

    /** @brief 这条接收器没有缓冲要刷，函数留空以满足接口。 */
    void flush() override {}

    /** @brief 接收器的名字，日志库用来区分不同输出。 */
    const char *name() const override { return "acc-login"; }

    std::string text;  // 到目前为止收到的全部日志
};

/** @brief 整个测试进程共用一个接收器。第一次需要日志时才创建。 */
std::shared_ptr<CaptureSink> g_capture;

/**
 * @brief 打开日志，并挂上内存接收器。已经开过就什么也不做。
 *
 * 异步写盘关掉，避免测试结束时还要等后台线程。
 */
void ensureLogger() {
    if (g_capture) {                                      // 已经挂过接收器
        return;
    }
    simlogger::LoggerConfig cfg;
    cfg.logDirectory = acctest::makeTempDir("loginlog");  // 文件仍要一个目录，即使主要看内存
    cfg.consoleEnabled = false;                          // 不往控制台打，避免和用例输出混在一起
    cfg.fileEnabled = true;
    cfg.asyncEnabled = false;                            // 当前线程写完再返回
    cfg.globalLevel = simlogger::LogLevel::Info;
    simlogger::SimLogger::instance().initialize(cfg);
    g_capture.reset(new CaptureSink());
    simlogger::SimLogger::instance().addSink(g_capture); // 之后的日志都会进 g_capture->text
}

/**
 * @brief 换成一份新的用户文件，并设置会话能活多久。
 * @param file users.json 的路径。
 * @param enabled 登录服务是否启用。
 * @param ttlMs 会话超时毫秒数。
 */
void useAuthFile(const std::string &file, bool enabled, int64_t ttlMs) {
    simauth::AuthConfig cfg;
    cfg.enabled = enabled;
    cfg.userFile = file;
    cfg.sessionTtlMs = ttlMs;
    std::unique_ptr<simauth::IAccountStore> store(new simauth::FileAccountStore(file));  // 账号存在这个文件里
    simauth::AuthService::instance().setAccountStore(std::move(store));  // 换掉上一份账号库
    simauth::AuthService::instance().configure(cfg);
    simauth::AuthService::instance().clearActiveSession();  // 清掉上一条用例留下的登录状态
}

}  // namespace

/**
 * @brief 正确口令通过并建立登录状态之后，才能做受保护操作。
 *
 * 受保护操作指注册、改口令、删除用户，以及需要登录的业务动作。
 * 未登录时这些入口由登录服务拒绝，不是只靠界面把按钮藏起来。
 */
TEST(AccLogin, ProtectedActionsRequireSession) {
    SCOPED_TRACE("用户身份验证");
    ensureLogger();
    const std::string file = acctest::makeTempDir("auth") + "/users.json";  // 每条用例用自己的用户文件
    useAuthFile(file, true, 8 * 3600 * 1000);             // 启用登录，会话 8 小时
    simauth::AuthService &auth = simauth::AuthService::instance();
    ASSERT_TRUE(auth.addUser("admin", kPassword, simauth::Role::Admin)) << auth.lastError();  // 先有一个管理员
    EXPECT_FALSE(auth.allowActive(simauth::Action::ManageUsers));  // 还没登录，不能管用户
    EXPECT_FALSE(auth.addUser("op", "other-pass", simauth::Role::Operator));  // 未登录时注册应失败

    const std::string sid = auth.login("admin", kPassword);  // 用正确口令登录
    ASSERT_FALSE(sid.empty()) << auth.lastError();           // 应得到一个非空会话号
    auth.setActiveSession(sid);                              // 把这个会话设成当前操作者
    EXPECT_TRUE(auth.allowActive(simauth::Action::ManageUsers));  // 管理员可以管用户
    EXPECT_TRUE(auth.allowActive(simauth::Action::StartStop));    // 管理员可以启停仿真
    EXPECT_TRUE(auth.addUser("op", "other-pass", simauth::Role::Operator)) << auth.lastError();  // 现在可以注册操作员

    auth.clearActiveSession();                               // 退出当前登录状态
    EXPECT_FALSE(auth.allow("", simauth::Action::Record));   // 空会话不能做记录操作
    const std::string opSid = auth.login("op", "other-pass");
    ASSERT_FALSE(opSid.empty());
    auth.setActiveSession(opSid);                           // 换成操作员
    EXPECT_FALSE(auth.removeUser("admin"));                 // 操作员不能删除管理员
    EXPECT_FALSE(auth.allowActive(simauth::Action::ManageUsers));  // 操作员也没有管用户的权限
}

/**
 * @brief 口令应以带独立随机盐的哈希保存。日志、错误提示和网络报文里不出现口令原文。
 *
 * simlogin 的查询结果没有口令字段，失败原因也不带回口令。
 * simauth 写入 users.json 的 password 是 pbkdf2 哈希。同一口令的两个账号盐不同。
 */
TEST(AccLogin, PasswordStorageLogAndWire) {
    SCOPED_TRACE("认证信息保护");
    ensureLogger();
    if (g_capture) {
        g_capture->text.clear();                             // 清掉前面用例留下的日志，只看这一条
    }
    simlogin::MemoryAccountStore store;                      // 这套实现做盐和慢哈希
    std::string error;
    ASSERT_TRUE(store.addUser("admin", kPassword, simlogin::Role::Admin, &error)) << error;
    ASSERT_TRUE(store.addUser("other", kPassword, simlogin::Role::Operator, &error)) << error;  // 同一口令，盐应不同
    simlogin::Account admin;
    EXPECT_TRUE(store.verify("admin", kPassword, &admin, &error)) << error;  // 正确口令通过
    EXPECT_EQ(admin.login, "admin");
    EXPECT_FALSE(store.verify("admin", "wrong-pass", nullptr, &error));      // 错误口令失败
    EXPECT_EQ(error, "登录失败");                            // 统一说法，不说明是口令错了还是账号没有
    EXPECT_EQ(error.find(kPassword), std::string::npos);     // 失败原因里没有口令原文
    std::vector<simlogin::Account> listed;
    ASSERT_TRUE(store.listUsers(&listed, &error));
    EXPECT_EQ(listed.size(), 2u);                            // 能列出两个账号；列表结构里没有口令字段

    const std::string file = acctest::makeTempDir("plain") + "/users.json";
    useAuthFile(file, true, 8 * 3600 * 1000);
    simauth::AuthService &auth = simauth::AuthService::instance();
    ASSERT_TRUE(auth.addUser("admin", kPassword, simauth::Role::Admin)) << auth.lastError();
    const std::string saved = acctest::readFile(file);       // 读出刚写的用户文件
    EXPECT_EQ(saved.find(kPassword), std::string::npos) << saved;
    EXPECT_NE(saved.find("pbkdf2-sha256$"), std::string::npos) << saved;
    const std::string adminSid = auth.login("admin", kPassword);  // 哈希核对后仍能登录
    ASSERT_FALSE(adminSid.empty()) << auth.lastError();
    auth.setActiveSession(adminSid);
    ASSERT_TRUE(auth.addUser("other", kPassword, simauth::Role::Operator)) << auth.lastError();
    const std::string both = acctest::readFile(file);
    EXPECT_EQ(both.find(kPassword), std::string::npos) << both;
    const std::string marker = "\"password\": \"";
    const std::string::size_type firstPass = both.find(marker);
    const std::string::size_type secondPass =
        firstPass == std::string::npos ? std::string::npos : both.find(marker, firstPass + marker.size());
    ASSERT_NE(firstPass, std::string::npos);
    ASSERT_NE(secondPass, std::string::npos);
    const std::string::size_type firstEnd = both.find('"', firstPass + marker.size());
    const std::string::size_type secondEnd = both.find('"', secondPass + marker.size());
    ASSERT_NE(firstEnd, std::string::npos);
    ASSERT_NE(secondEnd, std::string::npos);
    const std::string firstHash = both.substr(firstPass + marker.size(), firstEnd - (firstPass + marker.size()));
    const std::string secondHash = both.substr(secondPass + marker.size(), secondEnd - (secondPass + marker.size()));
    EXPECT_NE(firstHash, secondHash);                    // 同一口令，盐不同，哈希字段不同
    auth.clearActiveSession();
    EXPECT_TRUE(auth.login("admin", "not-the-pass").empty());  // 错误口令不应得到会话
    EXPECT_EQ(auth.lastError().find(kPassword), std::string::npos);  // 错误提示里没有口令
    EXPECT_EQ(g_capture->text.find(kPassword), std::string::npos) << g_capture->text;  // 日志里没有口令

    const std::string legacyFile = acctest::makeTempDir("legacy") + "/users.json";
    ASSERT_TRUE(acctest::writeFile(legacyFile,
                                   std::string("{\n  \"users\": [{\n") +
                                       "    \"username\": \"admin\",\n" +
                                       "    \"password\": \"" + kPassword + "\",\n" +
                                       "    \"role\": \"admin\"\n" +
                                       "  }]\n}\n"));
    useAuthFile(legacyFile, true, 8 * 3600 * 1000);      // 旧文件里仍是口令原文
    const std::string legacySid = auth.login("admin", kPassword);
    ASSERT_FALSE(legacySid.empty()) << auth.lastError();  // 原文仍能登录一次
    const std::string migrated = acctest::readFile(legacyFile);
    EXPECT_EQ(migrated.find(kPassword), std::string::npos) << migrated;  // 成功后文件里不再有原文
    EXPECT_NE(migrated.find("pbkdf2-sha256$"), std::string::npos) << migrated;
    EXPECT_FALSE(auth.login("admin", kPassword).empty()) << auth.lastError();  // 改写后的哈希仍能登录

    std::string sessionError;
    simsession::HostSession host = simsession::HostSession::generate(&sessionError);  // 生成宿主密钥
    ASSERT_TRUE(host.hasPrivate()) << sessionError;
    simsession::DisplaySession display =
        simsession::DisplaySession::loadPublicPem(host.publicPem(), &sessionError);  // 显控只拿公钥
    ASSERT_TRUE(display.valid()) << sessionError;
    std::string hello;
    ASSERT_TRUE(display.clientHello("desk-1", &hello, &sessionError)) << sessionError;  // 显控发起握手
    simsession::HostSession conn = host.openConnection();    // 宿主为这一次连接派生会话
    std::string ack;
    ASSERT_TRUE(conn.serverHello(hello, &ack, &sessionError)) << sessionError;  // 宿主应答
    ASSERT_TRUE(display.clientHelloAck(ack, &sessionError)) << sessionError;    // 显控确认，双方可以加密
    std::string sealed;
    ASSERT_TRUE(display.sealLogin("admin", kPassword, &sealed, &sessionError)) << sessionError;  // 把登录请求封起来
    EXPECT_EQ(sealed.find(kPassword), std::string::npos);    // 封好的报文里搜不到口令原文
    std::string user;
    std::string pass;
    ASSERT_TRUE(conn.openLogin(sealed, &user, &pass, &sessionError)) << sessionError;  // 宿主解出登录请求
    EXPECT_EQ(user, "admin");
    EXPECT_EQ(pass, kPassword);                             // 解开后口令应和原来一致
}

/**
 * @brief 认证成功后有会话，可以校验、退出和超时。退出或超时后，原会话不能再访问受保护功能。
 *
 * 超时时间由 useAuthFile 的毫秒参数配置。
 * 当前约定：同一账号再次登录不踢掉旧会话，两个会话各自退出。
 */
TEST(AccLogin, SessionLogoutTimeoutAndRepeatLogin) {
    SCOPED_TRACE("登录会话管理");
    const std::string file = acctest::makeTempDir("sess") + "/users.json";
    useAuthFile(file, true, 80);                             // 会话只活 80 毫秒，方便等它超时
    simauth::AuthService &auth = simauth::AuthService::instance();
    ASSERT_TRUE(auth.addUser("admin", kPassword, simauth::Role::Admin));
    const std::string sid = auth.login("admin", kPassword);
    ASSERT_FALSE(sid.empty());
    EXPECT_TRUE(auth.allow(sid, simauth::Action::ReplayQuery));  // 刚登录时可以查询回放
    std::this_thread::sleep_for(std::chrono::milliseconds(150)); // 睡过 80 毫秒的期限
    EXPECT_FALSE(auth.allow(sid, simauth::Action::ReplayQuery)); // 超时后同一会话号失效

    useAuthFile(file, true, 8 * 3600 * 1000);                // 改回 8 小时，避免下面的检查被超时干扰
    const std::string first = auth.login("admin", kPassword);
    const std::string second = auth.login("admin", kPassword);  // 同一账号再登录一次
    ASSERT_FALSE(first.empty());
    ASSERT_FALSE(second.empty());
    EXPECT_NE(first, second);                               // 两次得到不同的会话号
    EXPECT_TRUE(auth.allow(first, simauth::Action::StartStop));   // 旧会话仍有效
    EXPECT_TRUE(auth.allow(second, simauth::Action::StartStop));  // 新会话也有效
    auth.logout(first);                                     // 只退出第一个
    EXPECT_FALSE(auth.allow(first, simauth::Action::StartStop));
    EXPECT_TRUE(auth.allow(second, simauth::Action::StartStop));  // 第二个不被连坐
    auth.logout(second);
    EXPECT_FALSE(auth.allow(second, simauth::Action::StartStop)); // 两个都退出后都不能再操作
}

/**
 * @brief 错误口令、不存在的账号、停用账号，提示都应是「登录失败」，看不出账号在不在。
 *
 * simlogin 和 simauth 这三条都是「登录失败」。
 */
TEST(AccLogin, FailureMessageDoesNotRevealAccount) {
    SCOPED_TRACE("认证异常处理与记录");
    simlogin::MemoryAccountStore store;
    std::string error;
    ASSERT_TRUE(store.addUser("admin", kPassword, simlogin::Role::Admin, &error));
    ASSERT_TRUE(store.setEnabled("admin", false, &error)) << error;  // 把账号停用
    std::string wrong;
    std::string missing;
    std::string disabled;
    EXPECT_FALSE(store.verify("admin", "bad-pass", nullptr, &wrong));     // 口令错
    EXPECT_FALSE(store.verify("nobody", kPassword, nullptr, &missing));   // 账号不存在
    EXPECT_FALSE(store.verify("admin", kPassword, nullptr, &disabled));   // 账号停用，口令其实是对的
    EXPECT_EQ(wrong, "登录失败");
    EXPECT_EQ(missing, "登录失败");
    EXPECT_EQ(disabled, "登录失败");                     // 三种失败的文字必须相同

    ensureLogger();
    const std::string file = acctest::makeTempDir("fail") + "/users.json";
    useAuthFile(file, true, 8 * 3600 * 1000);
    simauth::AuthService &auth = simauth::AuthService::instance();
    ASSERT_TRUE(auth.addUser("admin", kPassword, simauth::Role::Admin));
    auth.setActiveSession(auth.login("admin", kPassword));  // 管理员登录后才能再注册别人
    ASSERT_TRUE(auth.addUser("op", "op-pass", simauth::Role::Operator)) << auth.lastError();
    simauth::UserPatch patch;
    patch.setEnabled = true;                            // 这次修改要改“是否启用”
    patch.enabled = false;                              // 把操作员停用
    ASSERT_TRUE(auth.updateUser("op", patch)) << auth.lastError();
    auth.clearActiveSession();                          // 退出管理员，后面的登录失败才有意义

    EXPECT_TRUE(auth.login("admin", "bad-pass").empty());
    const std::string wrongText = auth.lastError();     // 马上抄下来，下一次登录会覆盖 lastError
    EXPECT_TRUE(auth.login("nobody", "op-pass").empty());
    const std::string missingText = auth.lastError();
    EXPECT_TRUE(auth.login("op", "op-pass").empty());
    const std::string disabledText = auth.lastError();
    EXPECT_EQ(wrongText, "登录失败");
    EXPECT_EQ(missingText, "登录失败");
    EXPECT_EQ(disabledText, "登录失败") << disabledText;
    EXPECT_EQ(wrongText, missingText);                  // 口令错和账号不存在的提示相同
    EXPECT_EQ(wrongText, disabledText);                 // 停用的提示也应和它们相同
}
