#pragma once

/**
 * @file OdbcConnection.h
 * @brief 一条 DM8 ODBC 连接，只在 libsimdb 内部使用。
 *
 * SQL 句柄、驱动错误和参数绑定都留在这里。上层只拿 QueryResult 和 ExecResult。
 * open 负责登录，query/execute 负责语句，begin/commit/rollback 负责事务。
 * 连接串里有密码，不要写进日志。
 */

#include "DatabaseConfig.h"
#include "simdb/Database.h"

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif
#include <sql.h>
#include <sqlext.h>

#include <string>

namespace simdb {

// OdbcConnection 是 simdb 对 DM8 ODBC API 的唯一封装层。
// 上层只接收 QueryResult/ExecResult，不需要知道 SQLHDBC、SQLHSTMT 等细节。
class OdbcConnection {
public:
    // 初始对象不持有 SQLHDBC；真正连接由 open() 完成。
    OdbcConnection(void);
    // 析构时自动断开，保证异常返回路径也不会泄漏连接。
    ~OdbcConnection(void);

    OdbcConnection(const OdbcConnection &) = delete;
    OdbcConnection &operator=(const OdbcConnection &) = delete;

    // 使用 DSN 或 DRIVER/SERVER 连接串打开一个物理连接。
    // 在共享的 ODBC 环境下打开一条 DM8 物理连接。
    // environment 由 ConnectionPool 创建和销毁，本类只借用它。
    /** ***************************************************************************
     * @brief 创建 DBC、设置登录超时并连接；失败完整清理。
     * @param environment 借用池共享的 ENV；环境寿命必须覆盖本连接。
     * @param config 已校验配置。
     * @param error 失败诊断，不记录完整连接串。
     * @return 物理连接是否建立成功。
     *****************************************************************************/
    bool open(SQLHENV environment, const DatabaseConfig &config, std::string *error);
    // 断开当前连接并释放 SQLHDBC；可重复调用。
    void close(void);
    // 判断 SQLHDBC 是否有效。
    bool isOpen(void) const { return handle_ != SQL_NULL_HDBC; }
    // 判断最近一次操作是否发生连接级错误。
    bool isBroken(void) const { return broken_; }
    bool hasTransaction(void) const { return transaction_; }
    void markBroken(void) { broken_ = true; }

    // 参数全部采用绑定参数，禁止业务代码把用户输入直接拼到 SQL 中。
    // 执行查询并把结果复制到 QueryResult，语句句柄不会泄漏到上层。
    /** ***************************************************************************
     * @brief 执行参数化查询并完整复制结果，语句和参数缓冲区在返回前回收。
     *****************************************************************************/
    QueryResult query(const std::string &sql, const std::vector<DbValue> &params);
    // 执行 INSERT/UPDATE/DELETE/DDL 并返回影响行数。
    /** ***************************************************************************
     * @brief 每次调用只尝试执行一次参数化写入，不自动重放结果未知的 SQL。
     *****************************************************************************/
    ExecResult execute(const std::string &sql, const std::vector<DbValue> &params);
    // 关闭自动提交，开始当前连接上的事务。
    /** ***************************************************************************
     * @brief 关闭自动提交，当前物理连接进入事务。
     *****************************************************************************/
    ExecResult begin(void);
    // 提交事务并恢复自动提交。
    /** ***************************************************************************
     * @brief 提交并恢复自动提交；任一步失败标坏连接。
     *****************************************************************************/
    ExecResult commit(void);
    // 回滚事务并恢复自动提交。
    /** ***************************************************************************
     * @brief 回滚并恢复自动提交；失败不得复用连接。
     *****************************************************************************/
    ExecResult rollback(void);

private:
    // prepareAndBind 同时负责申请语句句柄和绑定参数。
    // 各个 vector 用来保证绑定期间参数内存地址始终有效。
    ExecResult prepareAndBind(const std::string &sql, const std::vector<DbValue> &params,
                              SQLHSTMT *statement, std::vector<std::string> *strings,
                              std::vector<SQLBIGINT> *integers, std::vector<double> *doubles,
                              std::vector<unsigned char> *booleans,
                              std::vector<SQLLEN> *indicators);
    std::string diagnostic(SQLSMALLINT handleType, SQLHANDLE handle);
    static std::string connectionString(const DatabaseConfig &config);

    SQLHDBC handle_; // DM8 ODBC 分配的连接句柄。
    bool broken_;    // true 时归还连接池后会销毁该连接，而不是复用。
    bool transaction_ = false; // 离开 Lease 时仍有未完成事务，必须回滚后才允许复用。
    int queryTimeoutSec_ = 10; // 每次创建语句句柄时设置，不依赖调用者记住超时。
};

}  // namespace simdb
