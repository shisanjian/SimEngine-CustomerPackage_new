#pragma once

/**
 * @file Database.h
 * @brief 插件使用达梦的公共入口：参数、查询结果、单例、事务和异步写。
 *
 * 调用方只看到 DbValue、QueryResult、ExecResult 和 Database，不包含 ODBC 头。
 * 进程里只有一个 Database，用 instance() 取得。宿主负责 initialize 和 shutdown。
 * 按结构体字段做增删改查用 Crud.h，那种调用不写 SQL。
 * 同步 query/execute 会占用连接直到语句结束，不要放进仿真实时回调。
 */

#include "simdb/Export.h"

#include <cstdint>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace simdb {

// 查询参数和查询结果只保留框架最常用的几种基础类型。
// 这样插件、模型不需要依赖 ODBC 头文件，也不会直接接触数据库句柄。
enum class ValueType {
    Null,   // SQL NULL，没有实际值。
    String, // 普通字符串，例如名称、状态和文本字段。
    Int64,  // 64 位整数，例如主键、数量和时间戳。
    Double, // 双精度小数，例如坐标、速度和比例。
    Bool    // 布尔值，绑定时按整数 0 或 1 传给驱动。
};

// 一个轻量的数据库参数值对象。
// 使用 DbValue() 或 DbValue(nullptr) 表示 SQL NULL；其他构造函数表示对应类型。
class DbValue {
public:
    /**
     * @brief 构造 SQL NULL，不等同于空字符串或 0。
     */
    DbValue(void) : type_(ValueType::Null), int64_(0), double_(0.0), bool_(false) {}
    /**
     * @brief 显式构造 SQL NULL。
     */
    explicit DbValue(std::nullptr_t) : DbValue() {}
    /**
     * @brief 复制 C 字符串；nullptr 表示 NULL。
     * @note 字符串内含 NUL 时请使用 std::string 重载保留完整字节。
     */
    explicit DbValue(const char *value)
        : type_(value ? ValueType::String : ValueType::Null), string_(value ? value : ""),
          int64_(0), double_(0.0), bool_(false) {}
    /**
     * @brief 复制字符串参数，调用方原对象可安全修改或销毁。
     */
    explicit DbValue(const std::string &value)
        : type_(ValueType::String), string_(value), int64_(0), double_(0.0), bool_(false) {}
    /**
     * @brief 保存 64 位整数参数。
     */
    explicit DbValue(std::int64_t value)
        : type_(ValueType::Int64), int64_(value), double_(0.0), bool_(false) {}
    /**
     * @brief 将常用 int 保存到 64 位整数槽位。
     */
    explicit DbValue(int value)
        : type_(ValueType::Int64), int64_(value), double_(0.0), bool_(false) {}
    /**
     * @brief 保存双精度参数；NaN/Inf 在执行入口被拒绝。
     */
    explicit DbValue(double value)
        : type_(ValueType::Double), int64_(0), double_(value), bool_(false) {}
    /**
     * @brief 保存布尔参数，执行时按整数 1 或 0 绑定。
     */
    explicit DbValue(bool value)
        : type_(ValueType::Bool), int64_(0), double_(0.0), bool_(value) {}

    /**
     * @brief 读取值类型；查询返回的非 NULL 列当前统一为 String。
     */
    ValueType type(void) const { return type_; }
    /**
     * @brief 判断 SQL NULL，读取结果前应先检查。
     */
    bool isNull(void) const { return type_ == ValueType::Null; }
    /**
     * @brief 取字符串槽位，不做数字解析或类型转换。
     */
    const std::string &asString(void) const { return string_; }
    /**
     * @brief 取 Int64 参数槽位；不能用它直接读取字符串形式的查询数值。
     */
    std::int64_t asInt64(void) const { return int64_; }
    /**
     * @brief 取 Double 槽位，不将 String 自动解析为 double。
     */
    double asDouble(void) const { return double_; }
    /**
     * @brief 取 Bool 槽位，不对字符串真假做转换。
     */
    bool asBool(void) const { return bool_; }

private:
    ValueType type_;       // 当前值的类型标签。
    std::string string_;   // 字符串值；其他类型时保持为空或未使用。
    std::int64_t int64_;   // 整数值；其他类型时保持为 0。
    double double_;        // 小数值；其他类型时保持为 0.0。
    bool bool_;            // 布尔值；其他类型时保持为 false。
};

// INSERT/UPDATE/DELETE/DDL 等非查询 SQL 的执行结果。
struct ExecResult {
    // success=false 时，error 中保存可直接打印给用户的错误信息。
    bool success = false;
    std::int64_t affectedRows = 0; // 驱动返回的影响行数，驱动无法提供时为 0。
    std::string error;              // 失败时的错误文本，成功时为空。

    /**
     * @brief 比较自然的成功判断写法：if (!result.ok()) { ... }。
     */
    bool ok(void) const { return success; }
    /**
     * @brief 构造一个成功结果，并可选填入影响行数。
     */
    static ExecResult succeeded(std::int64_t affectedRows = 0) {
        ExecResult result;
        result.success = true;
        result.affectedRows = affectedRows;
        return result;
    }
    static ExecResult failed(const std::string &error) {
        ExecResult result;
        result.error = error;
        return result;
    }
};

// SELECT 等查询 SQL 的完整结果。
struct QueryResult {
    // 查询结果的列名和行数据都已经从 ODBC 缓冲区复制出来，调用方可以安全持有。
    bool success = false;
    std::vector<std::string> columns;       // 列名，顺序与每一行的元素顺序一致。
    std::vector<std::vector<DbValue> > rows; // 查询行；rows[i][j] 对应第 i 行第 j 列。
    std::string error;                      // 失败时的错误文本，成功时为空。

    /**
     * @brief 判断查询是否成功；成功但没有数据时 rows 为空而 ok() 仍为 true。
     */
    bool ok(void) const { return success; }
    static QueryResult succeeded(void) {
        QueryResult result;
        result.success = true;
        return result;
    }
    static QueryResult failed(const std::string &error) {
        QueryResult result;
        result.error = error;
        return result;
    }
};

class Transaction;

class SIMDB_API Database {
public:
    /**
     * @brief 返回整个进程中唯一的数据库服务。
     * @return 由共享库拥有的引用；调用方不得 delete。
     * @note 宿主和插件必须链接并加载同一份 simdb 动态库。
     */
    static Database &instance(void);

    Database(const Database &) = delete;
    Database &operator=(const Database &) = delete;
    Database(Database&&) = delete;
    Database& operator=(Database&&) = delete;

    /**
     * @brief 宿主显式启动/恢复数据库服务；重复成功调用不创建第二个池。
     * @param configPath JSON 路径；为空时按环境变量/默认位置查找。
     * @return 成功 true；失败 false，原因见 lastError。
     * @note 失败不会终止仿真；已启动时不热加载配置。
     */
    bool initialize(const std::string &configPath = std::string());
    /**
     * @brief 停止接收新请求，排空异步任务并等待借出的连接归还。
     * @note 宿主统一调用；先停止生产者并销毁所有 Transaction，避免等待自身持有的连接。
     */
    void shutdown(void);
    /**
     * @brief 查询是否持有可用服务状态，不执行数据库 ping。
     * @return true 不保证下一次 SQL 一定成功；仍需检查每次结果。
     */
    bool isAvailable(void) const;
    /**
     * @brief 复制最近的初始化/服务级错误。
     * @note 单次 SQL 错误优先看该次结果的 error，不依赖共享 lastError。
     */
    std::string lastError(void) const;

    /**
     * @brief 同步 SELECT 查询并自动借还连接。
     * @param sql 参数化查询；值位置用 ?。
     * @param params 按 ? 顺序提供值；表名/列名不能当参数绑定。
     * @return 完整列名、行数据或错误；成功但零行仍 ok。
     * @note 当前非 NULL 结果统一按字符串返回，调用方自行安全转换。
     */
    QueryResult query(const std::string &sql,
                      const std::vector<DbValue> &params = std::vector<DbValue>());
    /**
     * @brief 同步执行 INSERT/UPDATE/DELETE/DDL。
     * @param sql 非查询 SQL；不要拼接不可信输入。
     * @param params 按占位符顺序绑定的值。
     * @return 影响行数/错误；驱动未知行数也按 0 返回。
     * @note 会等待借连接和驱动执行，不宜放入实时仿真事件处理函数。
     */
    ExecResult execute(const std::string &sql,
                       const std::vector<DbValue> &params = std::vector<DbValue>());
    /**
     * @brief 同一 SQL 的多组参数在一个事务内执行。
     * @param sql 一条参数化非查询 SQL。
     * @param rows 每一项是一组参数；空批次成功返回 0。
     * @return 任一行失败整批回滚；提交失败不自动重试。
     */
    ExecResult executeBatch(const std::string &sql,
                            const std::vector<std::vector<DbValue> > &rows);
    /**
     * @brief 将一次写入提交至库的有界后台队列。
     * @param sql 非查询 SQL。
     * @param params 参数按值捕获，调用方可释放原对象。
     * @return future；排队被拒绝时也返回已就绪的失败结果。
     * @note 返回 future 不代表发送成功；首次懒初始化仍可能同步等待，实时运行前应由宿主显式初始化。
     */
    std::future<ExecResult> executeAsync(
        const std::string &sql,
        const std::vector<DbValue> &params = std::vector<DbValue>());
    /**
     * @brief 等待已接受的异步任务清空，不取消 SQL。
     * @param timeoutMs 毫秒；负值无限等，0 只检查当前状态。
     * @return true=队列和在途计数均为 0；false=超时。
     * @note flush 不代表每条 SQL 成功，每个 future 仍需取结果。
     */
    bool flushAsyncWrites(int timeoutMs = 30000);

    /**
     * @brief 创建独占一条连接的事务。
     * @return 成功返回对象；失败返回 nullptr，原因见 lastError。
     * @note 事务不应跨线程共享；同一事务使用它自己的 query/execute。
     */
    std::unique_ptr<Transaction> beginTransaction(void);

private:
    // 唯一入口是 instance()：调用方不能自行创建或销毁服务，也不能复制/移动。
    Database(void);
    ~Database(void);
    // PImpl 隐藏互斥锁、连接池和线程实现，保持公共头文件轻量稳定。
    struct Impl;
    /**
     * @brief 被 query/execute 等入口调用，实现“用户可直接调用、服务按需初始化”。
     */
    bool ensureInitialized(void);
    bool initializeImpl(const std::string& configPath, bool automatic);
    // 使用 unique_ptr 管理隐藏实现，避免公共头文件暴露内部类型。
    std::unique_ptr<Impl> impl_;
};

class SIMDB_API Transaction {
public:
    /**
     * @brief 销毁未提交事务时自动回滚，并归还连接。
     */
    ~Transaction(void);

    Transaction(const Transaction &) = delete;
    Transaction &operator=(const Transaction &) = delete;

    /**
     * @brief 在事务固定连接上读取数据。
     * @param sql 参数化 SELECT。
     * @param params 值参数列表。
     * @return 结果或错误；结束后的事务不能使用。
     */
    QueryResult query(const std::string &sql,
                      const std::vector<DbValue> &params = std::vector<DbValue>());
    /**
     * @brief 在事务固定连接上执行写入。
     * @param sql 非查询 SQL。
     * @param params 值参数列表。
     * @return 结果或错误；不会自动提交。
     */
    ExecResult execute(const std::string &sql,
                       const std::vector<DbValue> &params = std::vector<DbValue>());
    /**
     * @brief 提交一次并立即结束事务、归还连接。
     * @return 提交结果；失败也不可继续使用此对象。
     * @note 失败时结果可能不确定，禁止盲目重放同一业务写入。
     */
    ExecResult commit(void);
    /**
     * @brief 回滚一次并结束事务、归还连接。
     * @return 回滚结果；失败连接会被淘汰。
     */
    ExecResult rollback(void);

private:
    // 只有 Database 能创建 Transaction，防止调用方拿到未绑定连接的事务对象。
    friend class Database;
    // 同样采用 PImpl 隐藏 Lease 和事务状态。
    struct Impl;
    /**
     * @brief 构造时接管 Database 借出的连接。
     */
    explicit Transaction(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace simdb
