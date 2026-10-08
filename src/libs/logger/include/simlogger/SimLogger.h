#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file SimLogger.h
 * @brief SimEngine 统一日志门面。业务只使用本 API，禁止调用 spdlog::info/error。
 *
 * 两种写法等价：
 *   SIM_INFO() << "Radar initialized";
 *   SimLogger::instance().info("Radar initialized");
 *
 * 插件必须复用宿主 initialize() 过的单例，不得自行 initialize 出第二套后端。
 * 头文件不包含任何 spdlog 头，因此模型/插件编译时看不到 spdlog 类型。
 */

#include "simlogger/Export.h"              // SIMLOGGER_API
#include "simlogger/LogConfig.h"           // initialize(LoggerConfig)
#include "simlogger/LogContext.h"          // context() 返回类型
#include "simlogger/LogLevel.h"            // LogLevel / LogCategory
#include "simlogger/LogRecord.h"           // submit(LogRecord)
#include "simlogger/sinks/DatabaseSink.h"  // setDatabaseSink / queryIndex
#include "simlogger/sinks/ILogSink.h"      // addSink

#include <memory>   // unique_ptr：LogStream 延迟分配 ostringstream；shared_ptr：sink
#include <ostream>  // 支持 SIM_INFO() << std::endl 这种 manipulator
#include <sstream>  // ostringstream：流式拼接消息
#include <string>   // 消息、模块名
#include <vector>   // queryIndex 返回值

namespace simlogger {

/**
 * @brief 进程内唯一日志门面（Meyers 单例，存在于 liblogger.dll）。
 * 业务线程调用 log()/submit() → 入异步队列 → 写线程 dispatch 到各 sink。
 */
class SIMLOGGER_API SimLogger {
public:
    static SimLogger &instance();  // 返回进程内唯一实例；首次调用时构造并一直活到进程退出

    /**
     * @brief 初始化主日志系统。宿主调用一次即可。
     * @return 若已经初始化则只更新等级等运行时配置，仍返回 true（插件不得借此新建 logger）
     */
    bool initialize(const LoggerConfig &config);

    /** @brief 刷盘并停止写线程。宿主退出前调用。 */
    void shutdown();

    bool isInitialized() const;  // 是否已经 startWriter / 创建过 sink

    LogContext &context();              // 非 const：引擎可 updateSimulation
    const LogContext &context() const;  // const：只读采集

    void setLevel(LogLevel level);                              // 运行时改全局阈值
    void setCategoryLevel(LogCategory category, LogLevel level);  // 运行时改某一类阈值；Off 表示改回继承全局
    LogLevel level() const;                                     // 当前全局阈值
    LogLevel categoryLevel(LogCategory category) const;         // 某类别有效阈值（未设置则返回全局）
    bool shouldLog(LogLevel level, LogCategory category) const; // 过滤：未初始化时 Info 及以上仍允许，避免启动早期丢日志

    void addSink(const std::shared_ptr<ILogSink> &sink);                 // 追加自定义输出（写线程回调）
    void setDatabaseSink(const std::shared_ptr<DatabaseSink> &sink);     // 替换数据库索引实现（达梦接入时用）
    std::shared_ptr<DatabaseSink> databaseSink() const;                  // 当前索引 sink，可能为空
    std::vector<LogIndexRecord> queryIndex(const LogQuery &query) const; // 走数据库索引查询；无 sink 返回空
    /** @brief 按索引里的路径和偏移回读一行全文。没有索引或文件打不开时返回 false。 */
    bool readIndexDetail(const LogIndexRecord &index, std::string *outLine) const;
    /**
     * @brief 测试辅助：为 true 时写线程暂停取队列，用来把队列撑满并观察丢弃。
     * 生产路径保持 false。暂停期间 Fatal 仍走同步写。
     */
    void setWriterPaused(bool paused);

    void log(LogLevel level, LogCategory category, const std::string &message);  // 模块名走上下文
    void log(LogLevel level, LogCategory category, const std::string &module,
             const std::string &message);                                        // 显式指定模块名
    void submit(const LogRecord &record);                                        // 已填好的记录直接入队/写出

    void trace(const std::string &message);  // SYSTEM + Trace
    void debug(const std::string &message);  // SYSTEM + Debug
    void info(const std::string &message);   // SYSTEM + Info
    void warn(const std::string &message);   // SYSTEM + Warn
    void error(const std::string &message);  // SYSTEM + Error
    void fatal(const std::string &message);  // SYSTEM + Fatal（同步写+flush）

    void info(LogCategory category, const std::string &message);   // 指定类别的 Info
    void warn(LogCategory category, const std::string &message);   // 指定类别的 Warn
    void error(LogCategory category, const std::string &message);  // 指定类别的 Error

    void flush();  // 立刻刷所有 sink，不停止写线程

private:
    SimLogger();                              // 单例构造：分配 Impl
    ~SimLogger();                             // 析构：shutdown 再 delete Impl
    SimLogger(const SimLogger &);             // 禁止拷贝，保证全局只有一份写线程
    SimLogger &operator=(const SimLogger &);  // 禁止赋值

    class Impl;   // 队列、写线程、sink 都藏在 cpp，头文件看不到 spdlog
    Impl *impl_;  // 堆上实现体
};

/**
 * @brief 流式日志。析构时提交，语句结束（分号）即入队返回。
 *
 * SIM_INFO() << "Radar initialized";
 * 若 shouldLog 为 false，则不分配 ostringstream，后续 << 全是空操作。
 */
class LogStream {
public:
    // 宏展开成 LogStream(level, 可选 category, 可选 module)
    explicit LogStream(LogLevel level,
                       LogCategory category = LogCategory::System,
                       const char *module = 0)
        : enabled_(SimLogger::instance().shouldLog(level, category)),  // 先问阈值，避免无谓拼字符串
          level_(level),                                               // 析构时原样交给 log()
          category_(category),                                         // 析构时原样交给 log()
          module_(module ? module : "") {                              // 空指针当成“不覆盖模块名”
        if (enabled_) {                                                // 只有真正会输出才分配流
            stream_.reset(new std::ostringstream());                   // C++14：不用 make_unique
        }
    }

    LogStream(LogStream &&other)                 // 允许返回临时对象（宏展开的右值）
        : enabled_(other.enabled_),
          level_(other.level_),
          category_(other.category_),
          module_(other.module_),
          stream_(std::move(other.stream_)) {    // 流所有权挪过来，避免析构时提交两次
        other.enabled_ = false;                  // 源对象析构时不再 submit
    }

    ~LogStream() {
        if (enabled_ && stream_) {               // 被移动走的对象 enabled_ 已是 false
            SimLogger::instance().log(level_, category_, module_, stream_->str());  // 语句结束才真正入队
        }
    }

    template <typename T>
    LogStream &operator<<(const T &value) {      // 任意可写入 ostream 的类型
        if (enabled_ && stream_) {               // 被过滤掉则完全不拼接，减少仿真热路径开销
            (*stream_) << value;
        }
        return *this;                            // 支持连续 << a << b
    }

    LogStream &operator<<(std::ostream &(*manip)(std::ostream &)) {  // 支持 std::endl / std::flush
        if (enabled_ && stream_ && manip) {
            (*stream_) << manip;
        }
        return *this;
    }

private:
    LogStream(const LogStream &);             // 禁止拷贝：两个对象析构会打两条相同日志
    LogStream &operator=(const LogStream &);  // 禁止赋值

    bool enabled_;                               // 本条是否过了等级过滤
    LogLevel level_;                             // 本条等级
    LogCategory category_;                       // 本条类别
    std::string module_;                         // 可选模块覆盖；空串表示走上下文
    std::unique_ptr<std::ostringstream> stream_; // 延迟分配的拼接缓冲
};

}  // namespace simlogger

/** 统一宏：业务与插件一律走这里，不要写 spdlog::info。可变参数可省略，或传类别、再加模块名。 */
#define SIM_TRACE(...) ::simlogger::LogStream(::simlogger::LogLevel::Trace, ##__VA_ARGS__)
#define SIM_DEBUG(...) ::simlogger::LogStream(::simlogger::LogLevel::Debug, ##__VA_ARGS__)
#define SIM_INFO(...) ::simlogger::LogStream(::simlogger::LogLevel::Info, ##__VA_ARGS__)
#define SIM_WARN(...) ::simlogger::LogStream(::simlogger::LogLevel::Warn, ##__VA_ARGS__)
#define SIM_ERROR(...) ::simlogger::LogStream(::simlogger::LogLevel::Error, ##__VA_ARGS__)
#define SIM_FATAL(...) ::simlogger::LogStream(::simlogger::LogLevel::Fatal, ##__VA_ARGS__)

#define SIM_LOG_SCOPE(module) \
    ::simlogger::LogScope SIMENGINE_LOG_SCOPE_INSTANCE_((module), ::simlogger::LogCategory::Model)  // 默认 MODEL 类别
#define SIM_LOG_SCOPE_C(module, category) \
    ::simlogger::LogScope SIMENGINE_LOG_SCOPE_INSTANCE_((module), (category))  // 显式指定类别
