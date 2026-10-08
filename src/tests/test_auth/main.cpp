/**
 * @file main.cpp
 * @brief 用户名和密码、角色、会话过期、安全日志不含口令。
 */

#include "simauth/AuthService.h"
#include "simauth/FileAccountStore.h"
#include "simauth/IAccountStore.h"
#include "simauth/Sha256.h"
#include "simlogger/SimLogger.h"

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#endif

namespace {

int g_failed = 0;

void expect(bool cond, const char *what) {
    if (!cond) {
        std::cout << "失败: " << what << std::endl;
        ++g_failed;
    } else {
        std::cout << "通过: " << what << std::endl;
    }
}

std::string todayYmd() {
    const std::time_t now = std::time(0);
    std::tm tm;
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return std::string(buf);
}

std::string readAll(const std::string &path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

}  // namespace

int main() {
#if defined(_WIN32)
    std::system("rmdir /s /q test_auth_logs");
    _mkdir("test_auth_logs");
#else
    std::system("rm -rf test_auth_logs");
#endif

    expect(simauth::sha256Hex("") ==
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
           "空串 SHA-256 与标准值一致");

    simlogger::LoggerConfig logCfg;
    logCfg.logDirectory = "test_auth_logs";
    logCfg.consoleEnabled = false;
    logCfg.fileEnabled = true;
    simlogger::SimLogger::instance().initialize(logCfg);

    simauth::AuthConfig cfg;
    cfg.enabled = true;
    cfg.userFile = "test_auth_logs/users.json";
    simauth::AuthService &auth = simauth::AuthService::instance();
    auth.configure(cfg);

    expect(!auth.addUser("op", "op-pass", simauth::Role::Operator), "第一个用户不能是操作员");
    expect(auth.lastError() == "第一个用户必须是管理员", "空库要求管理员");
    expect(auth.addUser("admin", "secret-admin", simauth::Role::Admin), "能创建第一个管理员");
    expect(!auth.addUser("analyst", "secret-analyst", simauth::Role::Analyst),
           "没有管理员会话不能再加用户");

    const std::string adminSid = auth.login("admin", "secret-admin");
    expect(!adminSid.empty(), "管理员口令正确能登录");
    auth.setActiveSession(adminSid);
    expect(auth.addUser("analyst", "secret-analyst", simauth::Role::Analyst),
           "管理员会话可以新增分析员");
    expect(auth.addUser("op", "op-pass", simauth::Role::Operator), "管理员会话可以新增操作员");
    expect(!auth.addUser("admin", "other", simauth::Role::Admin), "不能重复新增已有用户");
    expect(auth.lastError() == "用户已存在", "重复新增的原因是用户已存在");

    std::vector<simauth::UserInfo> listed;
    expect(auth.listUsers(&listed) && listed.size() == 3, "能列出全部用户");
    simauth::UserInfo found;
    expect(auth.findUser("admin", &found) && found.role == simauth::Role::Admin && found.enabled,
           "能查到管理员");
    expect(auth.addUser("temp", "temp-pass", simauth::Role::Operator), "可以新增临时用户");
    simauth::UserPatch patch;
    patch.setPassword = true;
    patch.password = "temp-new";
    patch.setRole = true;
    patch.role = simauth::Role::Analyst;
    expect(auth.updateUser("temp", patch), "能改口令和角色");
    expect(auth.login("temp", "temp-pass").empty(), "旧口令失效");
    expect(!auth.login("temp", "temp-new").empty(), "新口令可以登录");
    expect(auth.findUser("temp", &found) && found.role == simauth::Role::Analyst, "角色已改成分析员");
    expect(!auth.removeUser("admin"), "不能删除最后一个管理员");
    expect(auth.lastError() == "不能删除最后一个管理员", "删除最后一个管理员有明确原因");
    expect(auth.removeUser("temp"), "能删除临时用户");
    expect(!auth.findUser("temp", &found), "删除后查不到临时用户");
    auth.clearActiveSession();
    expect(!auth.listUsers(&listed), "没有管理员会话不能查用户");
    auth.setActiveSession(adminSid);

    expect(auth.login("admin", "wrong").empty(), "口令错误登录失败");
    expect(auth.login("nobody", "secret-admin").empty(), "没有这个账号也是登录失败");
    expect(auth.lastError() == "登录失败", "不区分没有账号和口令错误");
    expect(!auth.login("op", "op-pass").empty(), "口令正确可以登录");

    const std::string analystSid = auth.login("analyst", "secret-analyst");
    expect(!analystSid.empty(), "分析员可以登录");
    auth.setActiveSession(analystSid);
    expect(!auth.allowActive(simauth::Action::StartStop), "分析员不能启停");
    expect(!auth.allowActive(simauth::Action::LoadPlugin), "分析员不能装插件");
    expect(auth.allowActive(simauth::Action::ReplayQuery), "分析员可以回放查询");

    auth.setActiveSession(adminSid);
    expect(auth.allowActive(simauth::Action::LoadPlugin), "管理员可以装插件");
    expect(auth.allowActive(simauth::Action::StartStop), "管理员可以启停");

    cfg.sessionTtlMs = 0;
    auth.configure(cfg);
    const std::string expired = auth.login("admin", "secret-admin");
    expect(!expired.empty(), "有效期为零仍能发出会话号");
    auth.setActiveSession(expired);
    expect(!auth.allowActive(simauth::Action::StartStop), "过期会话不能再启停");
    expect(auth.lastError() == "会话无效或已过期", "过期原因写在 lastError");

    simauth::DatabaseAccountStore database;
    expect(!database.isConnected(), "数据库账号库未连接");
    expect(!database.load(), "数据库占位拒绝读取");

    simlogger::SimLogger::instance().flush();
    const std::string security = readAll("test_auth_logs/" + todayYmd() + "/security.log");
    expect(security.find("secret-admin") == std::string::npos, "安全日志不含管理员口令");
    expect(security.find("secret-analyst") == std::string::npos, "安全日志不含分析员口令");
    expect(security.find("op-pass") == std::string::npos, "安全日志不含操作员口令");
    expect(security.find("temp-pass") == std::string::npos, "安全日志不含临时口令");
    expect(security.find("temp-new") == std::string::npos, "安全日志不含改后的口令");
    expect(security.find("登录成功") != std::string::npos, "安全日志里有登录成功");

    cfg.enabled = false;
    auth.configure(cfg);
    auth.clearActiveSession();
    expect(auth.allowActive(simauth::Action::StartStop), "认证关闭时不拦启停");

    simauth::FileAccountStore shipped("../config/auth/users.json");
    if (!shipped.load() || shipped.userCount() == 0) {
        std::cout << "跳过: 产物根还没有 config/auth/users.json" << std::endl;
    } else {
        simauth::UserRecord shippedAdmin;
        expect(shipped.find("admin", &shippedAdmin), "默认用户是 admin");
        expect(shippedAdmin.password == "admin", "默认密码是 admin");
        expect(shippedAdmin.role == simauth::Role::Admin && shippedAdmin.enabled,
               "默认用户是启用的管理员");
        expect(readAll("../config/auth/users.json").find("初始密码") != std::string::npos,
               "默认用户文件带有中文说明");
    }

    const std::string commentedPath = "test_auth_logs/commented.json";
    {
        std::ofstream out(commentedPath.c_str(), std::ios::binary);
        out << "// 保留这行说明\n";
        out << "{\n  \"users\": [{\n";
        out << "    \"username\": \"admin\",\n";
        out << "    \"password\": \"admin\",\n";
        out << "    \"role\": \"admin\"\n";
        out << "  }]\n}\n";
    }
    simauth::FileAccountStore commented(commentedPath);
    simauth::UserRecord commentedAdmin;
    expect(commented.load() && commented.find("admin", &commentedAdmin), "带说明的用户文件能读入");
    commentedAdmin.enabled = false;
    expect(commented.upsert(commentedAdmin) && commented.save(), "保存带说明的用户文件");
    const std::string saved = readAll(commentedPath);
    expect(saved.find("// 保留这行说明") != std::string::npos, "保存后中文说明还在");
    expect(saved.find("\"username\": \"admin\"") != std::string::npos, "保存后仍是 JSON 账号");

    std::remove("test_auth_logs/users.json");
    simlogger::SimLogger::instance().shutdown();
    return g_failed == 0 ? 0 : 1;
}
