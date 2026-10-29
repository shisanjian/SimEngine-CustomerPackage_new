#pragma once

// 本文件定义“配置数据结构”和“配置加载函数”。
// 它不依赖 ODBC，因此配置解析可以在没有 DM8 服务时单独检查。

#include <cstddef>
#include <string>

namespace simdb {

// database.json 解析后的运行时配置。
// 结构保持简单，便于不同程序员只修改配置文件而不用修改业务代码。
struct DatabaseConfig {
    bool enabled = false;       // false 表示数据库服务暂不启用，默认不会阻塞仿真启动。
    std::string dsn;            // 已在操作系统注册的 ODBC DSN；非空时优先使用。
    std::string driver = "DM8 ODBC DRIVER"; // 无 DSN 连接时使用的 DM8 驱动名称。
    std::string host = "127.0.0.1";          // DM8 服务地址。
    int port = 5236;                          // DM8 默认端口。
    std::string database;                     // 数据库名，可按驱动要求为空。
    std::string username;                     // 登录用户名。
    std::string password;                     // 登录密码，SIMENGINE_DB_PASSWORD 可覆盖。
    std::string schema;                       // 可选模式/架构名。

    std::size_t minPoolSize = 2;       // 启动时预先建立的最小连接数。
    std::size_t maxPoolSize = 8;       // 并发高峰时允许扩展到的最大连接数。
    int acquireTimeoutMs = 3000;       // 借不到空闲连接时最多等待的毫秒数。
    int connectTimeoutSec = 5;         // 单条 ODBC 连接的登录超时时间。
    int queryTimeoutSec = 10;          // 语句执行超时，由 ODBC 驱动执行。
    int reconnectIntervalMs = 1000;    // 同一槽位建连失败后的最小重试间隔。

    bool asyncWriteEnabled = true;     // 是否创建异步写入后台线程。
    std::size_t asyncWorkers = 2;      // 异步写入线程数量。
    std::size_t asyncQueueSize = 10000;// 队列上限，防止高频写入导致内存无限增长。
};

// 从指定 JSON 文件读取 database 节点；成功返回 true，失败信息写入 error。
/** ***************************************************************************
 * @brief 严格读取 database JSON；全部校验成功才替换输出。
 * @param path 文件路径。
 * @param out 成功后的值对象，不能为 nullptr。
 * @param error 失败原因，可为空。
 * @return true=加载成功；false=保留旧 out。
 *****************************************************************************/
bool loadDatabaseConfigFile(const std::string &path, DatabaseConfig *out,
                            std::string *error);

}  // namespace simdb
