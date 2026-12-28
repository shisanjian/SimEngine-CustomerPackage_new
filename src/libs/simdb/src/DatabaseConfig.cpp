/**
 * @file DatabaseConfig.cpp
 * @brief 读取 config/database.json 里的 database 对象。
 *
 * 缺字段就保留 DatabaseConfig 里的默认值。字段类型不对、超出范围、
 * 文件打不开或超过 1 MiB，整次加载失败，不改调用方原来的配置。
 * 密码也可以不写在文件里，由环境变量 SIMENGINE_DB_PASSWORD 在更外层覆盖。
 */

#include "DatabaseConfig.h"
#include "ConfigJson.h"

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace simdb {
namespace {
using config_json::JsonValue;

/** ***************************************************************************
 * @brief 可选字段缺失时保留默认值；存在时严格校验类型与合法范围。
 *****************************************************************************/
void readBool(const JsonValue& object, const char* name, bool& value) {
    const auto* field = object.find(name);
    if (field) {
        try { value = field->asBool(); }
        catch (const std::runtime_error& error) {
            throw std::runtime_error(std::string(name) + ": " + error.what());
        }
    }
}
/** ***************************************************************************
 * @brief 可选字符串字段缺失时保留默认值；拒绝错类型和 NUL。
 *****************************************************************************/
void readString(const JsonValue& object, const char* name, std::string& value) {
    const auto* field = object.find(name);
    if (field) {
        try { value = field->asString(); }
        catch (const std::runtime_error& error) {
            throw std::runtime_error(std::string(name) + ": " + error.what());
        }
        if (value.find('\0') != std::string::npos) {
            throw std::runtime_error(std::string(name) + " 不允许包含 NUL 字符");
        }
    }
}
template<class T>
/** ***************************************************************************
 * @brief 先检查 JSON 整数类型和范围，再安全转换目标整数。
 *****************************************************************************/
void readInteger(const JsonValue& object, const char* name, T& value,
                 std::int64_t minimum, std::int64_t maximum) {
    const auto* field = object.find(name);
    if (field) {
        std::int64_t number;
        try { number = field->asInteger(); }
        catch (const std::runtime_error& error) {
            throw std::runtime_error(std::string(name) + ": " + error.what());
        }
        if ((number < minimum) || (number > maximum)) {
            throw std::runtime_error(std::string(name) + " 超出允许范围");
        }
        value = static_cast<T>(number); // 先校验再窄化，防止负数转 size_t 或整数溢出。
    }
}
} // namespace

/** ***************************************************************************
 * @brief 从 JSON 加载完整配置；全部校验成功后才替换输出对象。
 *****************************************************************************/
bool loadDatabaseConfigFile(const std::string& path, DatabaseConfig* out, std::string* error) {
    if (error) {
        error->clear();
    }
    try {
        if (!(out)) {
            throw std::runtime_error("配置输出指针为空");
        }
        std::ifstream input(path.c_str(), std::ios::binary);
        if (!(input)) {
            throw std::runtime_error("无法打开配置文件: " + path);
        }
        // 配置不是业务数据文件；限制大小，避免错误文件占用大量内存。
        input.seekg(0, std::ios::end);
        const auto length = input.tellg();
        if ((length < 0) || (length > 1024 * 1024)) {
            throw std::runtime_error("配置文件超过 1 MiB 或无法读取");
        }
        input.seekg(0);
        const std::string text((std::istreambuf_iterator<char>(input)), {});
        const auto root = config_json::parseJson(text);
        const auto& db = root.at("database");
        db.asObject();
        DatabaseConfig value; // 每次从安全默认值开始，失败不污染调用方原有配置。
        readBool(db, "enabled", value.enabled);
        readString(db, "dsn", value.dsn);
        readString(db, "driver", value.driver);
        readString(db, "host", value.host);
        readInteger(db, "port", value.port, 1, 65535);
        readString(db, "database", value.database);
        readString(db, "username", value.username);
        readString(db, "password", value.password);
        readString(db, "schema", value.schema);
        const auto* pool = db.find("pool");
        if (pool) {
            pool->asObject();
            readInteger(*pool, "minSize", value.minPoolSize, 0, 256);
            readInteger(*pool, "maxSize", value.maxPoolSize, 1, 256);
            readInteger(*pool, "acquireTimeoutMs", value.acquireTimeoutMs, 1, 3600000);
            readInteger(*pool, "connectTimeoutSec", value.connectTimeoutSec, 1, 3600);
            readInteger(*pool, "queryTimeoutSec", value.queryTimeoutSec, 1, 3600);
            readInteger(*pool, "reconnectIntervalMs", value.reconnectIntervalMs, 1, 3600000);
        }
        const auto* async = db.find("asyncWrite");
        if (async) {
            async->asObject();
            readBool(*async, "enabled", value.asyncWriteEnabled);
            readInteger(*async, "workers", value.asyncWorkers, 1, 64);
            readInteger(*async, "queueSize", value.asyncQueueSize, 1, 1000000);
        }
        if (value.minPoolSize > value.maxPoolSize) {
            throw std::runtime_error("pool.minSize 不能大于 maxSize");
        }
        if ((value.enabled) && (value.dsn.empty()) && ((value.driver.empty()) || (value.host.empty()))) {
            throw std::runtime_error("启用数据库时必须配置 dsn 或 driver/host");
        }
        *out = std::move(value);
        return true;
    } catch (const std::exception& exception) {
        if (error) {
            *error = std::string("database.json: ") + exception.what();
        }
        return false; // 配置失败由调用方处理，库不会终止仿真进程。
    }
}
} // namespace simdb
