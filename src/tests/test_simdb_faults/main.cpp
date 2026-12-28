/**
 * @file main.cpp
 * @brief 达梦访问库的失败路径。配置错误不连库；SQL、事务、池和异步队列连本机达梦。
 *
 * 不带参数时使用可执行文件上一级 config/database.json 作为可用配置。
 * 第一个参数可以改成别的可用配置路径。临时文件写在可执行文件旁边，不改那份配置。
 */

#include "simdb/Database.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <direct.h>
#else
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace {

int g_failed = 0;

void expect(bool cond, const char *what) {
    if (!(cond)) {
        std::cout << "失败: " << what << std::endl;
        ++g_failed;
    } else {
        std::cout << "通过: " << what << std::endl;
    }
}

void expectHas(bool failed, const std::string &error, const char *part, const char *what) {
    const bool ok = (failed) && (error.find(part) != std::string::npos);
    expect(ok, what);
    if (!(ok)) {
        std::cout << "  实际错误: " << error << std::endl;
    }
}

std::string cell(const simdb::QueryResult &result, std::size_t row, std::size_t column) {
    if ((!(result.ok())) || (row >= result.rows.size()) || (column >= result.rows[row].size())) {
        return "";
    }
    if (result.rows[row][column].isNull()) {
        return "";
    }
    return result.rows[row][column].asString();
}

void setPasswordEnv(const char *value) {
#if defined(_WIN32)
    // getenv 读的是 C 运行库里的环境，只改 Windows 进程环境块它看不见。
    _putenv_s("SIMENGINE_DB_PASSWORD", value ? value : "");
    SetEnvironmentVariableA("SIMENGINE_DB_PASSWORD", value);
#else
    if (value) {
        setenv("SIMENGINE_DB_PASSWORD", value, 1);
    }
    else {
        unsetenv("SIMENGINE_DB_PASSWORD");
    }
#endif
}

struct PasswordEnv {
    explicit PasswordEnv(const char *value) { setPasswordEnv(value); }
    ~PasswordEnv(void) { setPasswordEnv(nullptr); }
};

std::string executableDirectory(void) {
#if defined(_WIN32)
    wchar_t wide[32768];
    const DWORD count = GetModuleFileNameW(nullptr, wide, 32768);
    if ((count == 0) || (count >= 32768)) {
        return ".";
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(count),
                                           nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) {
        return ".";
    }
    std::string path(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(count), &path[0], bytes, nullptr, nullptr);
#else
    char buffer[4096] = {};
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) {
        return ".";
    }
    const std::string path(buffer, static_cast<std::size_t>(length));
#endif
    const auto slash = path.find_last_of("\\/");
    if (slash == std::string::npos) {
        return ".";
    }
    return path.substr(0, slash);
}

void makeDir(const std::string &path) {
#if defined(_WIN32)
    _mkdir(path.c_str());
#else
    mkdir(path.c_str(), 0755);  /* octal */
#endif
}

void writeFile(const std::string &path, const std::string &text) {
    std::ofstream output(path.c_str(), (std::ios::binary) | (std::ios::trunc));
    output << text;
}

std::string readFile(const std::string &path) {
    std::ifstream input(path.c_str(), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

std::string quotedAfter(const std::string &text, const char *key) {
    const auto keyPos = text.find(std::string("\"") + key + "\"");
    if (keyPos == std::string::npos) {
        return "";
    }
    const auto colon = text.find(':', keyPos);
    if (colon == std::string::npos) {
        return "";
    }
    const auto first = text.find('"', colon + 1);
    if (first == std::string::npos) {
        return "";
    }
    const auto second = text.find('"', first + 1);
    if (second == std::string::npos) {
        return "";
    }
    return text.substr(first + 1, second - first - 1);
}

std::string connectionBody(const std::string &driver, const std::string &host,
                           const std::string &user, const std::string &password,
                           int port) {
    return std::string("    \"driver\": \"") + driver + "\",\n"
        + "    \"host\": \"" + host + "\",\n"
        + "    \"port\": " + std::to_string(port) + ",\n"
        + "    \"username\": \"" + user + "\",\n"
        + "    \"password\": \"" + password + "\"";
}

std::string joinFields(const std::string &body, const std::string &more) {
    if (more.empty()) {
        return body;
    }
    return body + ",\n" + more;
}

std::string databaseJson(bool enabled, const std::string &body) {
    return std::string("{\n  \"database\": {\n    \"enabled\": ")
        + (enabled ? "true" : "false") + ",\n" + body + "  }\n}\n";
}

}  // namespace

int main(int argc, char **argv) {
    const std::string exeDir = executableDirectory();
    const std::string goodPath = argc > 1 ? argv[1] : exeDir + "/../config/database.json";
    const std::string tempDir = exeDir + "/simdb-fault";
    makeDir(tempDir);
    const std::string goodText = readFile(goodPath);
    const std::string driver = quotedAfter(goodText, "driver");
    const std::string host = quotedAfter(goodText, "host");
    const std::string user = quotedAfter(goodText, "username");
    const std::string password = quotedAfter(goodText, "password");
    const std::string live = connectionBody(
        driver.empty() ? "DM8 ODBC DRIVER" : driver,
        host.empty() ? "127.0.0.1" : host,
        user.empty() ? "SYSDBA" : user,
        password, 5236);

    simdb::Database &db = simdb::Database::instance();

    expect(!(db.initialize(tempDir + "/missing.json")), "配置文件不存在时初始化失败");
    expectHas(true, db.lastError(), "无法打开配置文件", "缺失文件有明确错误");
    expect(!(db.isAvailable()), "配置失败后服务不可用");
    const simdb::QueryResult beforeReady = db.query("SELECT USER");
    expect(!(beforeReady.ok()), "未连上时查询返回失败而不是抛异常");

    writeFile(tempDir + "/bad.json", "{ this is not json");
    expect(!(db.initialize(tempDir + "/bad.json")), "非法 JSON 初始化失败");
    expectHas(true, db.lastError(), "JSON", "非法 JSON 指出解析错误");

    writeFile(tempDir + "/empty.json", "");
    expect(!(db.initialize(tempDir + "/empty.json")), "空文件初始化失败");
    expectHas(true, db.lastError(), "JSON", "空文件指出 JSON 错误");

    writeFile(tempDir + "/no-key.json", "{ \"other\": 1 }\n");
    expect(!(db.initialize(tempDir + "/no-key.json")), "缺少 database 字段时失败");
    expectHas(true, db.lastError(), "database", "缺少字段时点名 database");

    writeFile(tempDir + "/not-object.json", "{ \"database\": [] }\n");
    expect(!(db.initialize(tempDir + "/not-object.json")), "database 不是对象时失败");
    expectHas(true, db.lastError(), "对象", "database 类型错误有说明");

    writeFile(tempDir + "/enabled-type.json", "{ \"database\": { \"enabled\": \"yes\" } }\n");
    expect(!(db.initialize(tempDir + "/enabled-type.json")), "enabled 类型错误时失败");
    expectHas(true, db.lastError(), "布尔", "enabled 必须是布尔值");

    writeFile(tempDir + "/port-type.json",
              databaseJson(true, std::string("    \"driver\": \"") + driver + "\",\n"
                                   + "    \"host\": \"" + host + "\",\n"
                                   + "    \"port\": \"5236\",\n"
                                   + "    \"username\": \"" + user + "\",\n"
                                   + "    \"password\": \"" + password + "\"\n"));
    expect(!(db.initialize(tempDir + "/port-type.json")), "端口写成字符串时失败");
    expectHas(true, db.lastError(), "整数", "端口必须是整数");

    writeFile(tempDir + "/port-zero.json", databaseJson(true, connectionBody(driver, host, user, password, 0)));
    expect(!(db.initialize(tempDir + "/port-zero.json")), "端口 0 被拒绝");
    expectHas(true, db.lastError(), "超出允许范围", "端口 0 说明超出范围");

    writeFile(tempDir + "/port-big.json", databaseJson(true, connectionBody(driver, host, user, password, 70000)));
    expect(!(db.initialize(tempDir + "/port-big.json")), "端口 70000 被拒绝");
    expectHas(true, db.lastError(), "超出允许范围", "过大端口说明超出范围");

    writeFile(tempDir + "/pool.json",
              databaseJson(true, joinFields(live, "    \"pool\": { \"minSize\": 5, \"maxSize\": 1 }")));
    expect(!(db.initialize(tempDir + "/pool.json")), "minSize 大于 maxSize 时失败");
    expectHas(true, db.lastError(), "不能大于", "连接池大小关系有说明");

    writeFile(tempDir + "/max-zero.json",
              databaseJson(true, joinFields(live, "    \"pool\": { \"maxSize\": 0 }")));
    expect(!(db.initialize(tempDir + "/max-zero.json")), "maxSize 为 0 时失败");
    expectHas(true, db.lastError(), "超出允许范围", "maxSize 下限有说明");

    writeFile(tempDir + "/workers.json",
              databaseJson(true, joinFields(live, "    \"asyncWrite\": { \"workers\": 0 }")));
    expect(!(db.initialize(tempDir + "/workers.json")), "异步线程数为 0 时失败");
    expectHas(true, db.lastError(), "超出允许范围", "异步线程数下限有说明");

    writeFile(tempDir + "/queue.json",
              databaseJson(true, joinFields(live, "    \"asyncWrite\": { \"queueSize\": 0 }")));
    expect(!(db.initialize(tempDir + "/queue.json")), "异步队列长度为 0 时失败");
    expectHas(true, db.lastError(), "超出允许范围", "异步队列长度下限有说明");

    writeFile(tempDir + "/no-target.json",
              "{ \"database\": { \"enabled\": true, \"driver\": \"\", \"host\": \"\", \"username\": \"SYSDBA\" } }\n");
    expect(!(db.initialize(tempDir + "/no-target.json")), "没有驱动和地址时失败");
    expectHas(true, db.lastError(), "dsn", "缺少连接目标时要求 dsn 或 driver/host");

    writeFile(tempDir + "/dup.json",
              "{ \"database\": { \"enabled\": false, \"enabled\": false } }\n");
    expect(!(db.initialize(tempDir + "/dup.json")), "重复键被拒绝");
    expectHas(true, db.lastError(), "重复键", "重复键有说明");

    writeFile(tempDir + "/huge.json", std::string(1024 * 1024 + 32, 'x'));
    expect(!(db.initialize(tempDir + "/huge.json")), "超过 1 MiB 的配置被拒绝");
    expectHas(true, db.lastError(), "1 MiB", "超大文件有说明");

    writeFile(tempDir + "/disabled.json",
              std::string("// 关闭数据库\n") + databaseJson(false, live));
    expect(!(db.initialize(tempDir + "/disabled.json")), "enabled 为 false 时不连接");
    expectHas(true, db.lastError(), "database is disabled", "关闭开关有明确错误");
    const simdb::QueryResult whileDisabled = db.query("SELECT USER");
    expect(!(whileDisabled.ok()) && whileDisabled.error.find("database is disabled") != std::string::npos,
           "关闭后普通查询不会自行重连");

    expect(db.initialize(goodPath), "用可用配置恢复连接");
    if (!(db.isAvailable())) {
        std::cout << "  " << db.lastError() << std::endl;
        std::cout << "达梦异常测试中断，共 " << g_failed << " 项" << std::endl;
        db.shutdown();
        return 1;
    }
    expect(db.initialize(tempDir + "/disabled.json"), "已经连上时再次初始化不热加载坏配置");
    const simdb::QueryResult stillUp = db.query("SELECT USER");
    expect(stillUp.ok() && !(stillUp.rows.empty()) && cell(stillUp, 0, 0) == "SYSDBA",
           "拒绝热加载后原连接仍能读到用户");

    std::vector<simdb::DbValue> pluginName;
    pluginName.push_back(simdb::DbValue(std::string("sample.echo")));
    const simdb::QueryResult dual = db.query("SELECT USER, ? FROM DUAL", pluginName);
    expect(dual.ok() && cell(dual, 0, 0) == "SYSDBA" && cell(dual, 0, 1) == "sample.echo",
           "插件示例用的参数查询能读回");

    const simdb::QueryResult none = db.query(
        "SELECT NAME FROM SYSOBJECTS WHERE TYPE$ = 'SCH' AND NAME = 'SIMDB_NO_SUCH_SCHEMA'");
    expect((none.ok()) && (none.rows.empty()), "查无数据时仍然成功");

    const simdb::ExecResult badSql = db.execute("SELECT FROM");
    expect((!(badSql.ok())) && (!(badSql.error.empty())), "非法 SQL 返回错误");
    const simdb::QueryResult afterBad = db.query("SELECT USER");
    expect(afterBad.ok(), "一条 SQL 失败后连接池仍可查询");

    std::string broken = "SELECT USER";
    broken.push_back('\0');
    expect(!(db.execute(broken).ok()), "SQL 中夹带空字符被拒绝");
    expect(!(db.execute("").ok()), "空 SQL 被拒绝");

    expect(!(db.execute("INSERT INTO SIMDB_FAULT(ID, SPEED) VALUES(?, ?)",
                       std::vector<simdb::DbValue>(1, simdb::DbValue(std::numeric_limits<double>::quiet_NaN())))
                .ok()),
           "NaN 参数被拒绝");
    expect(db.execute("INSERT INTO SIMDB_FAULT(ID, SPEED) VALUES(?, ?)",
                      std::vector<simdb::DbValue>(1, simdb::DbValue(std::numeric_limits<double>::infinity())))
               .error.find("non-finite") != std::string::npos,
           "Inf 参数被拒绝");

    expect(db.execute("DROP TABLE IF EXISTS SIMDB_FAULT").ok(), "清理旧异常探针表");
    expect(db.execute("CREATE TABLE SIMDB_FAULT ("
                      "ID INT NOT NULL, NAME VARCHAR(64), SPEED DEC(10,2), FLAG INT, "
                      "PRIMARY KEY(ID))")
               .ok(),
           "创建异常探针表");

    std::vector<simdb::DbValue> mismatch;
    mismatch.push_back(simdb::DbValue(1));
    const simdb::ExecResult mismatchResult = db.execute(
        "INSERT INTO SIMDB_FAULT(ID, NAME, SPEED) VALUES(?, ?, ?)", mismatch);
    expect((!(mismatchResult.ok())) && (!(mismatchResult.error.empty())), "参数个数不足时失败");
    expect(db.query("SELECT ID FROM SIMDB_FAULT").ok(), "参数错误后仍能查询");

    std::vector<std::vector<simdb::DbValue> > emptyBatch;
    expect(db.executeBatch("INSERT INTO SIMDB_FAULT(ID) VALUES(?)", emptyBatch).ok(), "空批次成功且不写行");

    std::vector<simdb::DbValue> nanRow;
    nanRow.push_back(simdb::DbValue(1));
    nanRow.push_back(simdb::DbValue(std::numeric_limits<double>::quiet_NaN()));
    expect(db.execute("INSERT INTO SIMDB_FAULT(ID, SPEED) VALUES(?, ?)", nanRow).error.find("non-finite") !=
               std::string::npos,
           "写入语句里的 NaN 被拒绝");
    expect(db.query("SELECT ID FROM SIMDB_FAULT WHERE ID = 1").rows.empty(), "被拒绝的 NaN 没有落库");

    std::vector<simdb::DbValue> nullRow;
    nullRow.push_back(simdb::DbValue(1));
    nullRow.push_back(simdb::DbValue(nullptr));
    nullRow.push_back(simdb::DbValue(true));
    expect(db.execute("INSERT INTO SIMDB_FAULT(ID, NAME, FLAG) VALUES(?, ?, ?)", nullRow).ok(),
           "NULL 和布尔参数可以写入");
    const simdb::QueryResult nullRead = db.query("SELECT NAME, FLAG FROM SIMDB_FAULT WHERE ID = 1");
    expect((nullRead.ok()) && (nullRead.rows.size() == 1) && (nullRead.rows[0][0].isNull()), "NULL 列读回仍是 NULL");
    const std::string flagText = cell(nullRead, 0, 1);
    expect((flagText == "1") || (flagText == "true") || (flagText == "TRUE"), "布尔 true 读回为 1");
    if ((flagText != "1") && (flagText != "true") && (flagText != "TRUE")) {
        std::cout << "  FLAG=[" << flagText << "]" << std::endl;
    }

    std::vector<std::vector<simdb::DbValue> > rolled;
    std::vector<simdb::DbValue> firstOk;
    firstOk.push_back(simdb::DbValue(2));
    firstOk.push_back(simdb::DbValue(std::string("要回滚")));
    std::vector<simdb::DbValue> duplicate;
    duplicate.push_back(simdb::DbValue(1));
    duplicate.push_back(simdb::DbValue(std::string("主键冲突")));
    rolled.push_back(firstOk);
    rolled.push_back(duplicate);
    const simdb::ExecResult batch = db.executeBatch(
        "INSERT INTO SIMDB_FAULT(ID, NAME) VALUES(?, ?)", rolled);
    expect(!(batch.ok()), "批次中一行失败则整批失败");
    expect(db.query("SELECT ID FROM SIMDB_FAULT WHERE ID = 2").rows.empty(), "失败批次没有留下前面的行");

    {
        std::unique_ptr<simdb::Transaction> transaction = db.beginTransaction();
        expect(static_cast<bool>(transaction), "可以开启事务");
        if (transaction) {
            std::vector<simdb::DbValue> row;
            row.push_back(simdb::DbValue(3));
            row.push_back(simdb::DbValue(std::string("未提交")));
            expect(transaction->execute("INSERT INTO SIMDB_FAULT(ID, NAME) VALUES(?, ?)", row).ok(),
                   "事务内写入成功");
            const simdb::QueryResult inside = transaction->query("SELECT NAME FROM SIMDB_FAULT WHERE ID = 3");
            expect(cell(inside, 0, 0) == "未提交", "同一事务能读到自己写入的行");
            expect(transaction->rollback().ok(), "显式回滚成功");
            expect(!(transaction->query("SELECT NAME FROM SIMDB_FAULT WHERE ID = 3").ok()),
                   "回滚后事务不能再查询");
            expect(!(transaction->commit().ok()), "回滚后不能再提交");
        }
    }
    expect(db.query("SELECT ID FROM SIMDB_FAULT WHERE ID = 3").rows.empty(), "回滚的行外面看不到");

    {
        std::unique_ptr<simdb::Transaction> transaction = db.beginTransaction();
        expect(static_cast<bool>(transaction), "可以再次开启事务");
        if (transaction) {
            std::vector<simdb::DbValue> row;
            row.push_back(simdb::DbValue(4));
            row.push_back(simdb::DbValue(std::string("已提交")));
            expect(transaction->execute("INSERT INTO SIMDB_FAULT(ID, NAME) VALUES(?, ?)", row).ok(),
                   "待提交的写入成功");
            expect(transaction->commit().ok(), "提交成功");
            expect(!(transaction->execute("INSERT INTO SIMDB_FAULT(ID) VALUES(?)",
                                         std::vector<simdb::DbValue>(1, simdb::DbValue(5)))
                        .ok()),
                   "提交后不能继续写");
        }
    }
    expect(cell(db.query("SELECT NAME FROM SIMDB_FAULT WHERE ID = 4"), 0, 0) == "已提交",
           "提交的行可以读到");

    std::vector<simdb::DbValue> asyncRow;
    asyncRow.push_back(simdb::DbValue(6));
    asyncRow.push_back(simdb::DbValue(std::string("异步")));
    std::future<simdb::ExecResult> asyncResult = db.executeAsync(
        "INSERT INTO SIMDB_FAULT(ID, NAME) VALUES(?, ?)", asyncRow);
    expect(db.flushAsyncWrites(10000), "异步写入在限时内排空");
    const simdb::ExecResult asyncDone = asyncResult.get();
    expect(asyncDone.ok(), "异步写入成功");
    if (!(asyncDone.ok())) {
        std::cout << "  " << asyncDone.error << std::endl;
    }
    expect(cell(db.query("SELECT NAME FROM SIMDB_FAULT WHERE ID = 6"), 0, 0) == "异步", "异步写入的行可以读到");

    std::vector<std::thread> readers;
    std::vector<int> readerOk(4, 0);
    for (int i = 0; i < 4; ++i) {
        readers.push_back(std::thread([&db, &readerOk, i] {
            const simdb::QueryResult result = db.query("SELECT USER");
            if ((result.ok()) && (!(result.rows.empty()))) {
                readerOk[i] = 1;
            }
        }));
    }
    for (std::size_t i = 0; i < readers.size(); ++i) {
        readers[i].join();
    }
    expect((readerOk[0]) && (readerOk[1]) && (readerOk[2]) && (readerOk[3]), "四个线程同时读都成功");

    const simdb::QueryResult notIdentifier = db.query(
        "SELECT * FROM ?", std::vector<simdb::DbValue>(1, simdb::DbValue(std::string("SIMDB_FAULT"))));
    expect(!(notIdentifier.ok()), "表名不能当作问号参数");

    db.shutdown();
    expect(!(db.query("SELECT USER").ok()), "关闭后查询失败");
    expect(!(db.execute("SELECT USER").ok()), "关闭后执行失败");
    expect(!(db.beginTransaction()), "关闭后不能开启事务");
    std::future<simdb::ExecResult> asyncClosed = db.executeAsync("INSERT INTO SIMDB_FAULT(ID) VALUES(7)");
    expect(!(asyncClosed.get().ok()), "关闭后异步写入失败");
    db.shutdown();
    expect(!(db.isAvailable()), "重复关闭后仍然不可用");

    writeFile(tempDir + "/bad-password.json",
              databaseJson(true, joinFields(connectionBody(driver.empty() ? "DM8 ODBC DRIVER" : driver,
                                                           host.empty() ? "127.0.0.1" : host, user,
                                                           "not-the-password", 5236),
                                            "    \"pool\": { \"minSize\": 1, \"maxSize\": 2, \"connectTimeoutSec\": 3 }")));
    expect(!(db.initialize(tempDir + "/bad-password.json")), "密码错误时初始化失败");
    expect(!(db.lastError().empty()), "密码错误有诊断信息");
    if (db.isAvailable()) {
        std::cout << "  意外连上了: " << db.lastError() << std::endl;
    }
    std::cout << "  密码错误诊断: " << db.lastError() << std::endl;

    writeFile(tempDir + "/bad-port.json",
              databaseJson(true, joinFields(connectionBody(driver.empty() ? "DM8 ODBC DRIVER" : driver,
                                                           host.empty() ? "127.0.0.1" : host, user, password, 1),
                                            "    \"pool\": { \"minSize\": 1, \"maxSize\": 1, \"connectTimeoutSec\": 1 }")));
    expect(!(db.initialize(tempDir + "/bad-port.json")), "端口无人监听时初始化失败");
    expect(!(db.lastError().empty()), "连不上端口时有诊断信息");
    std::cout << "  错误端口诊断: " << db.lastError() << std::endl;

    {
        PasswordEnv wrong("not-the-password");
        expect(!(db.initialize(goodPath)), "环境变量中的错误密码覆盖配置文件");
        expect(!(db.lastError().empty()), "环境变量密码错误有诊断信息");
    }
    expect(db.initialize(goodPath), "清掉环境变量后用配置文件恢复");

    writeFile(tempDir + "/one-conn.json",
              databaseJson(true, joinFields(live,
                                            "    \"pool\": { \"minSize\": 1, \"maxSize\": 1, \"acquireTimeoutMs\": 400 }")));
    db.shutdown();
    expect(db.initialize(tempDir + "/one-conn.json"), "切换到只有一条连接的池");
    {
        std::unique_ptr<simdb::Transaction> held = db.beginTransaction();
        expect(static_cast<bool>(held), "事务占住唯一连接");
        const simdb::QueryResult waited = db.query("SELECT USER");
        expect((!(waited.ok())) && (waited.error.find("timed out") != std::string::npos), "池满后等待超时");
        if ((waited.ok()) || (waited.error.find("timed out") == std::string::npos)) {
            std::cout << "  实际错误: " << waited.error << std::endl;
        }
        if (held) {
            held->rollback();
        }
    }
    expect(db.query("SELECT USER").ok(), "归还连接后又能查询");

    writeFile(tempDir + "/tiny-queue.json",
              databaseJson(true, joinFields(live,
                                            "    \"pool\": { \"minSize\": 2, \"maxSize\": 4 },\n"
                                            "    \"asyncWrite\": { \"enabled\": true, \"workers\": 1, \"queueSize\": 1 }")));
    db.shutdown();
    expect(db.initialize(tempDir + "/tiny-queue.json"), "切换到长度为 1 的异步队列");
    expect(db.execute("DROP TABLE IF EXISTS SIMDB_FAULT").ok(), "队列测试前清理探针表");
    expect(db.execute("CREATE TABLE SIMDB_FAULT (ID INT NOT NULL, NAME VARCHAR(64), PRIMARY KEY(ID))").ok(),
           "队列测试重建探针表");
    expect(db.execute("INSERT INTO SIMDB_FAULT(ID, NAME) VALUES(1, '行锁')").ok(), "放入一行供事务锁住");
    {
        std::unique_ptr<simdb::Transaction> held = db.beginTransaction();
        std::vector<simdb::DbValue> hold;
        hold.push_back(simdb::DbValue(std::string("占用")));
        hold.push_back(simdb::DbValue(1));
        expect(static_cast<bool>(held) &&
                   held->execute("UPDATE SIMDB_FAULT SET NAME = ? WHERE ID = ?", hold).ok(),
               "事务锁住探针行");
        std::vector<simdb::DbValue> blocked;
        blocked.push_back(simdb::DbValue(std::string("后台")));
        blocked.push_back(simdb::DbValue(1));
        std::future<simdb::ExecResult> blocking = db.executeAsync(
            "UPDATE SIMDB_FAULT SET NAME = ? WHERE ID = ?", blocked);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        std::future<simdb::ExecResult> queued = db.executeAsync(
            "UPDATE SIMDB_FAULT SET NAME = ? WHERE ID = ?", blocked);
        std::future<simdb::ExecResult> rejected = db.executeAsync(
            "UPDATE SIMDB_FAULT SET NAME = ? WHERE ID = ?", blocked);
        const simdb::ExecResult rejectedResult = rejected.get();
        expect(!(rejectedResult.ok()) && rejectedResult.error.find("queue is full") != std::string::npos,
               "异步队列满时立即失败");
        if ((rejectedResult.ok()) || (rejectedResult.error.find("queue is full") == std::string::npos)) {
            std::cout << "  实际错误: " << rejectedResult.error << std::endl;
        }
        if (held) {
            held->rollback();
        }
        expect(blocking.wait_for(std::chrono::seconds(10)) == std::future_status::ready, "锁放开后后台任务结束");
        expect(queued.wait_for(std::chrono::seconds(10)) == std::future_status::ready, "排队任务结束");
        if (blocking.valid()) {
            blocking.get();
        }
        if (queued.valid()) {
            queued.get();
        }
        expect(db.flushAsyncWrites(5000), "缩队列测试排空");
    }

    db.shutdown();
    expect(db.initialize(goodPath), "异常场景结束后恢复原配置");
    expect(db.execute("DROP TABLE IF EXISTS SIMDB_FAULT").ok(), "删除异常探针表");
    expect(db.query("SELECT TABLE_NAME FROM USER_TABLES WHERE TABLE_NAME = 'SIMDB_FAULT'").rows.empty(),
           "系统目录里已经没有异常探针表");
    const simdb::QueryResult probe = db.query(
        "SELECT ID, NAME FROM SIMDB_READ_PROBE ORDER BY ID");
    expect(probe.ok() && cell(probe, 0, 1) == "探针甲" && cell(probe, 1, 1) == "探针乙",
           "原来的读表探针数据还在");
    db.shutdown();

    if (g_failed != 0) {
        std::cout << "达梦异常测试失败，共 " << g_failed << " 项" << std::endl;
        return 1;
    }
    std::cout << "达梦异常测试通过" << std::endl;
    return 0;
}
