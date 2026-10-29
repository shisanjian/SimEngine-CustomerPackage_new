#include "OdbcConnection.h"

// std::max 用于保证字符串参数的列宽至少为 1。
#include <algorithm>
// memcpy/字符串缓冲区相关的标准 C 函数头文件。
#include <cstring>
#include <cmath>
#include <limits>
// 用于构造连接串和拼接多条 ODBC 诊断信息。
#include <sstream>

namespace simdb {
namespace {

/** ***************************************************************************
 * @brief 判断 ODBC 原生返回码；SUCCESS_WITH_INFO 仍属于成功。
 *****************************************************************************/
bool succeeded(SQLRETURN code) {
    // SQL_SUCCESS_WITH_INFO 仍然表示操作完成，只需把提示留给调用方继续使用。
    return code == SQL_SUCCESS || code == SQL_SUCCESS_WITH_INFO;
}

#if defined(_WIN32)
/** ***************************************************************************
 * @brief 达梦驱动要靠 DM_HOME 找到加密模块。没设置时从已注册的 ODBC 驱动位置推断。
 *****************************************************************************/
void ensureDmHome(const DatabaseConfig& config) {
    if (GetEnvironmentVariableA("DM_HOME", nullptr, 0) > 0) return;
    const std::string driverName = config.driver.empty() ? std::string("DM8 ODBC DRIVER") : config.driver;
    const std::string keyPath = "SOFTWARE\\ODBC\\ODBCINST.INI\\" + driverName;
    HKEY key = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, keyPath.c_str(), 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return;
    char path[1024] = {};
    DWORD size = sizeof(path);
    DWORD type = 0;
    const LONG rc = RegQueryValueExA(key, "Driver", nullptr, &type, reinterpret_cast<BYTE*>(path), &size);
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || path[0] == '\0') return;
    const std::string driverPath(path);
    const auto slash = driverPath.find_last_of("\\/");
    if (slash == std::string::npos) return;
    const std::string bin = driverPath.substr(0, slash);
    std::string home = bin;
    const auto parent = bin.find_last_of("\\/");
    if (parent != std::string::npos) {
        const std::string leaf = bin.substr(parent + 1);
        if (leaf == "bin" || leaf == "BIN") home = bin.substr(0, parent);
    }
    SetEnvironmentVariableA("DM_HOME", home.c_str());
}
#endif

// 语句句柄不跨调用持有；返回或异常离开时都释放。
struct StatementGuard {
    SQLHSTMT& handle;
    explicit StatementGuard(SQLHSTMT& value) : handle(value) {}
    ~StatementGuard() { if (handle != SQL_NULL_HSTMT) SQLFreeHandle(SQL_HANDLE_STMT, handle); }
};
// ODBC 连接值使用大括号引用，值内部的右花括号必须写两次。
/** ***************************************************************************
 * @brief 转义连接串值的右花括号，防止分号等字符破坏连接参数。
 *****************************************************************************/
std::string quote(const std::string& value) {
    // 达梦 Windows 驱动把 SERVER={127.0.0.1} 当成非法地址。只有值里有空格或分隔符时才加花括号。
    const bool special = value.empty() || value.find_first_of(" ;{}") != std::string::npos;
    if (!special) return value;
    std::string result = "{";
    for (char character : value) {
        result += character;
        if (character == '}') result += '}';
    }
    return result + "}";
}
}  // namespace

/** ***************************************************************************
 * @brief 创建无连接句柄的对象，不进行网络访问。
 *****************************************************************************/
OdbcConnection::OdbcConnection() : handle_(SQL_NULL_HDBC), broken_(false) {}

/** ***************************************************************************
 * @brief 自动断开并释放物理连接，异常退出同样回收。
 *****************************************************************************/
OdbcConnection::~OdbcConnection() {
    close();
}

/** ***************************************************************************
 * @brief 根据 DSN 或主机/端口组装连接串，并转义账号、密码等字段。
 *****************************************************************************/
std::string OdbcConnection::connectionString(const DatabaseConfig& config) {
    std::ostringstream out;
    if (!config.dsn.empty()) out << "DSN=" << quote(config.dsn) << ";";
    else {
        out << "DRIVER=" << quote(config.driver) << ";SERVER=" << quote(config.host)
            << ";TCP_PORT=" << config.port << ";";
        if (!config.database.empty()) out << "DATABASE=" << quote(config.database) << ";";
    }
    out << "UID=" << quote(config.username) << ";PWD=" << quote(config.password) << ";";
    if (!config.schema.empty()) out << "SCHEMA=" << quote(config.schema) << ";";
    return out.str(); // 此字符串含密码，不打印到日志。
}

/** ***************************************************************************
 * @brief 申请物理连接，设置登录超时并登录；任一步失败都回收句柄。
 *****************************************************************************/
bool OdbcConnection::open(SQLHENV environment, const DatabaseConfig& config, std::string* error) {
#if defined(_WIN32)
    ensureDmHome(config);
#endif
    close();
    queryTimeoutSec_ = config.queryTimeoutSec;
    auto rc = SQLAllocHandle(SQL_HANDLE_DBC, environment, &handle_);
    if (!succeeded(rc)) {
        handle_ = SQL_NULL_HDBC;
        if (error) *error = "SQLAllocHandle(DBC) failed";
        return false;
    }
    rc = SQLSetConnectAttr(handle_, SQL_LOGIN_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(config.connectTimeoutSec)), 0);
    if (succeeded(rc)) {
        const auto text = connectionString(config);
        // 不接收含密码的输出连接串，避免它在日志/诊断路径被误用。
        rc = SQLDriverConnectA(handle_, nullptr,
            reinterpret_cast<SQLCHAR*>(const_cast<char*>(text.c_str())),
            SQL_NTS, nullptr, 0, nullptr, SQL_DRIVER_NOPROMPT);
    }
    if (succeeded(rc))
        rc = SQLSetConnectAttr(handle_, SQL_ATTR_AUTOCOMMIT,
            reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(SQL_AUTOCOMMIT_ON)), 0);
    if (!succeeded(rc)) {
        if (error) *error = diagnostic(SQL_HANDLE_DBC, handle_);
        close();
        return false;
    }
    return true;
}

/** ***************************************************************************
 * @brief 断开并释放连接；允许重复调用，不将任何句柄暴露给业务模块。
 *****************************************************************************/
void OdbcConnection::close() {
    // close 允许重复调用，便于异常路径和连接池回收路径安全复用。
    // 先断开，再释放句柄；顺序不能反过来。
    if (handle_ != SQL_NULL_HDBC) {
        SQLDisconnect(handle_);
        SQLFreeHandle(SQL_HANDLE_DBC, handle_);
        handle_ = SQL_NULL_HDBC;
    }
    broken_ = false; // 仅在对象已清理/重新连接的受控路径复位，不掩盖操作中的断线。
    transaction_ = false; // 原生事务结束且自动提交恢复成功后才允许复用。
}

/** ***************************************************************************
 * @brief 收集所有 ODBC 诊断；任何阶段的连接级错误都会使该连接退出复用。
 *****************************************************************************/
std::string OdbcConnection::diagnostic(SQLSMALLINT handleType, SQLHANDLE handle) {
    // ODBC 错误可能包含多条诊断记录，这里拼接后一次性返回，方便日志定位。
    std::ostringstream out;
    SQLCHAR state[6] = {0};
    SQLCHAR message[1024] = {0};
    SQLINTEGER native = 0;
    SQLSMALLINT length = 0;
    // ODBC 诊断记录编号从 1 开始，直到 SQL_NO_DATA。
    for (SQLSMALLINT record = 1;; ++record) {
        const SQLRETURN rc = SQLGetDiagRecA(handleType, handle, record, state, &native, message,
                                             sizeof(message), &length);
        if (rc == SQL_NO_DATA) break;
        if (!succeeded(rc)) break;
        if (state[0] == '0' && state[1] == '8') broken_ = true;
        if (std::memcmp(state, "HYT01", 5) == 0) broken_ = true;
        if (out.tellp() > 0) out << " | ";
        out << "[" << state << "] " << message;
    }
    return out.str().empty() ? "ODBC operation failed" : out.str();
}

/** ***************************************************************************
 * @brief 设置语句超时、预编译 SQL 并绑定参数；缓冲区由调用方持续持有。
 *****************************************************************************/
ExecResult OdbcConnection::prepareAndBind(const std::string &sql,
                                          const std::vector<DbValue> &params,
                                          SQLHSTMT *statement,
                                          std::vector<std::string> *strings,
                                          std::vector<SQLBIGINT> *integers,
                                          std::vector<double> *doubles,
                                          std::vector<unsigned char> *booleans,
                                          std::vector<SQLLEN> *indicators) {
    // 参数和 SQL 先做本地校验，再调用驱动；不允许 SQL 被 NUL 静默截断。
    if (sql.empty() || sql.find('\0') != std::string::npos ||
        params.size() > std::numeric_limits<SQLUSMALLINT>::max())
        return ExecResult::failed("invalid SQL or too many parameters");
    for (const auto& value : params)
        if (value.type() == ValueType::Double && !std::isfinite(value.asDouble()))
            return ExecResult::failed("non-finite SQL parameter");
    // 语句句柄和参数缓冲区都属于本次调用，执行结束后立即释放。
    *statement = SQL_NULL_HSTMT;
    // 每条 SQL 使用独立的语句句柄，函数返回前由 query/execute 释放。
    SQLRETURN rc = SQLAllocHandle(SQL_HANDLE_STMT, handle_, statement);
    if (!succeeded(rc)) return ExecResult::failed("SQLAllocHandle(STMT) failed");
    // 查询/写入统一设置超时；驱动不支持时明确返回错误，不假装有超时保护。
    rc = SQLSetStmtAttr(*statement, SQL_ATTR_QUERY_TIMEOUT,
        reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(queryTimeoutSec_)), 0);
    if (!succeeded(rc)) {
        const auto error = diagnostic(SQL_HANDLE_STMT, *statement);
        SQLFreeHandle(SQL_HANDLE_STMT, *statement);
        *statement = SQL_NULL_HSTMT;
        return ExecResult::failed(error);
    }
    // 先预编译 SQL，再绑定参数；? 占位符的顺序必须与 params 顺序一致。
    rc = SQLPrepareA(*statement, reinterpret_cast<SQLCHAR *>(const_cast<char *>(sql.c_str())), SQL_NTS);
    if (!succeeded(rc)) {
        const std::string error = diagnostic(SQL_HANDLE_STMT, *statement);
        SQLFreeHandle(SQL_HANDLE_STMT, *statement);
        *statement = SQL_NULL_HSTMT;
        return ExecResult::failed(error);
    }

    // 预留空间避免 vector 扩容导致已绑定参数地址失效。
    strings->reserve(params.size());
    integers->reserve(params.size());
    doubles->reserve(params.size());
    booleans->reserve(params.size());
    indicators->reserve(params.size());
    for (std::size_t i = 0; i < params.size(); ++i) {
        // ODBC 要求绑定地址在 SQLExecute 前保持有效，因此先把所有参数复制到 vector。
        const DbValue &param = params[i];
        // 先设置字符串类型作为默认值；下面根据 DbValue 类型覆盖。
        SQLSMALLINT valueType = SQL_VARCHAR;
        SQLSMALLINT inputType = SQL_C_CHAR;
        SQLULEN columnSize = 4096;
        SQLPOINTER value = 0;
        SQLLEN bufferLength = 0;
        SQLLEN *indicator = 0;
        if (param.type() == ValueType::Null) {
            // NULL 没有实际数据地址，indicator 告诉 ODBC 这是 SQL_NULL_DATA。
            valueType = SQL_VARCHAR;
            inputType = SQL_C_CHAR;
            indicators->push_back(SQL_NULL_DATA);
            indicator = &indicators->back();
        } else if (param.type() == ValueType::String) {
            // string vector 保存真实字符数据，绑定地址指向 vector 内部字符串。
            strings->push_back(param.asString());
            value = const_cast<char *>((*strings)[strings->size() - 1].c_str());
            // 使用明确字节数而非 SQL_NTS，因此字符串参数可以包含 NUL。
            bufferLength = static_cast<SQLLEN>(strings->back().size());
            indicators->push_back(bufferLength);
            indicator = &indicators->back();
            columnSize = std::max<std::size_t>(1, strings->back().size());
        } else if (param.type() == ValueType::Int64) {
            // SQLBIGINT 与 C++ int64 对应，用于主键、时间戳和数量等字段。
            integers->push_back(param.asInt64());
            value = &(*integers)[integers->size() - 1];
            inputType = SQL_C_SBIGINT;
            valueType = SQL_BIGINT;
            columnSize = 19;
            bufferLength = sizeof(SQLBIGINT);
        } else if (param.type() == ValueType::Double) {
            // double 直接按 SQL_DOUBLE 绑定。
            doubles->push_back(param.asDouble());
            value = &(*doubles)[doubles->size() - 1];
            inputType = SQL_C_DOUBLE;
            valueType = SQL_DOUBLE;
            columnSize = 15;
            bufferLength = sizeof(double);
        } else {
            // 剩余类型只能是 Bool。达梦驱动按 SQL_BIT 绑定时会把 true 写成 0，
            // 所以这里改成和整数相同的 0/1，整型列和比特列都能收下。
            integers->push_back(param.asBool() ? 1 : 0);
            value = &(*integers)[integers->size() - 1];
            inputType = SQL_C_SBIGINT;
            valueType = SQL_BIGINT;
            columnSize = 19;
            bufferLength = sizeof(SQLBIGINT);
            (void)booleans;
        }
        // ODBC 参数序号从 1 开始，而 C++ vector 下标从 0 开始，所以这里加 1。
        rc = SQLBindParameter(*statement, static_cast<SQLUSMALLINT>(i + 1), SQL_PARAM_INPUT,
                              inputType, valueType, columnSize, 0, value, bufferLength,
                              indicator);
        if (!succeeded(rc)) {
            const std::string error = diagnostic(SQL_HANDLE_STMT, *statement);
            SQLFreeHandle(SQL_HANDLE_STMT, *statement);
            *statement = SQL_NULL_HSTMT;
            return ExecResult::failed(error);
        }
    }
    return ExecResult::succeeded();
}

/** ***************************************************************************
 * @brief 执行一次非查询语句，返回影响行数；错误不会触发自动重放。
 *****************************************************************************/
ExecResult OdbcConnection::execute(const std::string &sql, const std::vector<DbValue> &params) {
    // execute 覆盖 INSERT/UPDATE/DELETE/DDL 等不返回行集的 SQL。
    if (!isOpen() || broken_) return ExecResult::failed("database connection is not open");
    SQLHSTMT statement = SQL_NULL_HSTMT;
    std::vector<std::string> strings;
    std::vector<SQLBIGINT> integers;
    std::vector<double> doubles;
    std::vector<unsigned char> booleans;
    std::vector<SQLLEN> indicators;
    StatementGuard guard(statement); // 必须先释放语句，再销毁驱动借用的参数缓冲区。
    ExecResult prepared = prepareAndBind(sql, params, &statement, &strings, &integers, &doubles,
                                         &booleans, &indicators);
    if (!prepared.ok()) return prepared;
    // 参数绑定完成后才执行 SQL；此时所有绑定缓冲区仍然有效。
    const SQLRETURN rc = SQLExecute(statement);
    if (rc == SQL_NO_DATA) return ExecResult::succeeded(); // 更新/删除零行也是成功。
    if (!succeeded(rc)) {
        const std::string error = diagnostic(SQL_HANDLE_STMT, statement);

        return ExecResult::failed(error);
    }
    // 某些 DDL 驱动可能返回未知行数，此时统一按 0 对外报告。
    SQLLEN affected = 0;
    if (!succeeded(SQLRowCount(statement, &affected)))
        return ExecResult::failed(diagnostic(SQL_HANDLE_STMT, statement));

    return ExecResult::succeeded(static_cast<std::int64_t>(affected < 0 ? 0 : affected));
}

/** ***************************************************************************
 * @brief 完整读取列名和行数据；NULL 保持为空值，其余结果以字符串返回。
 *****************************************************************************/
QueryResult OdbcConnection::query(const std::string &sql, const std::vector<DbValue> &params) {
    // query 将结果完整复制为普通 C++ 对象，调用者无需维护 ODBC 语句句柄。
    QueryResult result;
    if (!isOpen() || broken_) return QueryResult::failed("database connection is not open");
    SQLHSTMT statement = SQL_NULL_HSTMT;
    std::vector<std::string> strings;
    std::vector<SQLBIGINT> integers;
    std::vector<double> doubles;
    std::vector<unsigned char> booleans;
    std::vector<SQLLEN> indicators;
    StatementGuard guard(statement); // 必须先释放语句，再销毁驱动借用的参数缓冲区。
    ExecResult prepared = prepareAndBind(sql, params, &statement, &strings, &integers, &doubles,
                                         &booleans, &indicators);
    if (!prepared.ok()) return QueryResult::failed(prepared.error);
    const SQLRETURN executeCode = SQLExecute(statement);
    if (executeCode == SQL_NO_DATA) return QueryResult::succeeded();
    if (!succeeded(executeCode)) {
        const std::string error = diagnostic(SQL_HANDLE_STMT, statement);

        return QueryResult::failed(error);
    }
    // 先获取结果列数量，再读取每列名称和每行数据。
    SQLSMALLINT columnCount = 0;
    if (!succeeded(SQLNumResultCols(statement, &columnCount))) {
        const std::string error = diagnostic(SQL_HANDLE_STMT, statement);

        return QueryResult::failed(error);
    }
    for (SQLUSMALLINT col = 1; col <= static_cast<SQLUSMALLINT>(columnCount); ++col) {
        // 先读取列名；数据类型统一转成字符串，避免把 DM8 类型细节泄漏给插件。
        std::vector<SQLCHAR> name(256, 0);
        SQLSMALLINT nameLength = 0, dataType = 0, decimalDigits = 0, nullable = 0;
        // 这一版 Windows 头文件里 SQLDescribeColA 的列宽是 32 位；Linux 的 unixODBC 是 SQLULEN。
#if defined(_WIN32)
        SQLUINTEGER columnSize = 0;
#else
        SQLULEN columnSize = 0;
#endif
        auto code = SQLDescribeColA(statement, col, name.data(), static_cast<SQLSMALLINT>(name.size()),
            &nameLength, &dataType, &columnSize, &decimalDigits, &nullable);
        if (!succeeded(code)) return QueryResult::failed(diagnostic(SQL_HANDLE_STMT, statement));
        if (nameLength >= static_cast<SQLSMALLINT>(name.size())) {
            if (nameLength == std::numeric_limits<SQLSMALLINT>::max())
                return QueryResult::failed("column name is too long");
            name.resize(static_cast<std::size_t>(nameLength) + 1);
            code = SQLDescribeColA(statement, col, name.data(), static_cast<SQLSMALLINT>(name.size()),
                &nameLength, &dataType, &columnSize, &decimalDigits, &nullable);
            if (!succeeded(code)) return QueryResult::failed(diagnostic(SQL_HANDLE_STMT, statement));
        }
        result.columns.emplace_back(reinterpret_cast<char*>(name.data()), static_cast<std::size_t>(nameLength));
    }
    // SQLFetch 每次移动到下一行，直到返回 SQL_NO_DATA。
    for (;;) {
        const SQLRETURN fetchCode = SQLFetch(statement);
        if (fetchCode == SQL_NO_DATA) break;
        if (!succeeded(fetchCode)) {
            const std::string error = diagnostic(SQL_HANDLE_STMT, statement);

            return QueryResult::failed(error);
        }
        std::vector<DbValue> row;
        for (SQLUSMALLINT col = 1; col <= static_cast<SQLUSMALLINT>(columnCount); ++col) {
            // SQLGetData 可能分多段返回大字段，所以循环拼接直到本列结束。
            std::string value;
            bool isNull = false;
            // 每列使用 SQL_C_CHAR 读取，避免把 DM8 的具体字段类型暴露给公共接口。
            for (;;) {
                char buffer[1024] = {0};
                SQLLEN indicator = 0;
                const SQLRETURN getCode = SQLGetData(statement, col, SQL_C_CHAR, buffer,
                                                     sizeof(buffer), &indicator);
                if (getCode == SQL_NO_DATA) break; // 无剩余片段是正常结束，不能当作读取失败。
                if (!succeeded(getCode)) {
                    const std::string error = diagnostic(SQL_HANDLE_STMT, statement);

                    return QueryResult::failed(error);
                }
                // 先判断 API 成功，再读取指示器；失败时输出参数不能作为有效数据。
                if (indicator == SQL_NULL_DATA) {
                    isNull = true;
                    break;
                }
                // 大字段可能分多次返回，逐段追加到普通 string。
                // 已知长度按字节追加；未知总长时只扫描当前缓冲区，防止越界。
                const auto count = indicator >= 0 ?
                    std::min<std::size_t>(static_cast<std::size_t>(indicator), sizeof(buffer) - 1) :
                    static_cast<std::size_t>(std::find(buffer, buffer + sizeof(buffer), '\0') - buffer);
                value.append(buffer, count);
                if (getCode == SQL_SUCCESS) break;
            }
            row.push_back(isNull ? DbValue() : DbValue(value));
        }
        result.rows.push_back(row);
    }

    result.success = true;
    return result;
}

/** ***************************************************************************
 * @brief 在当前连接关闭自动提交；调用方必须在同一 Lease 内完成事务。
 *****************************************************************************/
ExecResult OdbcConnection::begin() {
    if (!isOpen() || broken_ || transaction_) return ExecResult::failed("connection cannot begin transaction");
    const auto rc = SQLSetConnectAttr(handle_, SQL_ATTR_AUTOCOMMIT,
        reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(SQL_AUTOCOMMIT_OFF)), 0);
    if (!succeeded(rc)) {
        const auto error = diagnostic(SQL_HANDLE_DBC, handle_);
        broken_ = true; // 无法确认连接属性是否已生效，保守丢弃。
        return ExecResult::failed(error);
    }
    transaction_ = true;
    return ExecResult::succeeded();
}

/** ***************************************************************************
 * @brief 提交后恢复自动提交；失败不继续改连接属性，也不重试提交。
 *****************************************************************************/
ExecResult OdbcConnection::commit() {
    if (!isOpen() || broken_ || !transaction_) return ExecResult::failed("transaction is not active");
    auto rc = SQLEndTran(SQL_HANDLE_DBC, handle_, SQL_COMMIT);
    if (succeeded(rc))
        rc = SQLSetConnectAttr(handle_, SQL_ATTR_AUTOCOMMIT,
            reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(SQL_AUTOCOMMIT_ON)), 0);
    if (!succeeded(rc)) {
        const auto error = diagnostic(SQL_HANDLE_DBC, handle_);
        broken_ = true;
        return ExecResult::failed(error);
    }
    transaction_ = false;
    return ExecResult::succeeded();
}

/** ***************************************************************************
 * @brief 回滚后恢复自动提交；失败则丢弃连接，防止事务状态污染后续请求。
 *****************************************************************************/
ExecResult OdbcConnection::rollback() {
    if (!isOpen() || broken_ || !transaction_) return ExecResult::failed("transaction is not active");
    auto rc = SQLEndTran(SQL_HANDLE_DBC, handle_, SQL_ROLLBACK);
    if (succeeded(rc))
        rc = SQLSetConnectAttr(handle_, SQL_ATTR_AUTOCOMMIT,
            reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(SQL_AUTOCOMMIT_ON)), 0);
    if (!succeeded(rc)) {
        const auto error = diagnostic(SQL_HANDLE_DBC, handle_);
        broken_ = true;
        return ExecResult::failed(error);
    }
    transaction_ = false;
    return ExecResult::succeeded();
}
} // namespace simdb
