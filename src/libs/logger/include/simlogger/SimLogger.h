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
    /**
     * @brief 返回进程内唯一实例；首次调用时构造并一直活到进程退出
     */
    static SimLogger &instance(void);

    /**
     * @brief 初始化主日志系统。宿主调用一次即可。
     * @return 若已经初始化则只更新等级等运行时配置，仍返回 true（插件不得借此新建 logger）
     */
    bool initialize(const LoggerConfig &config);

    /** @brief 刷盘并停止写线程。宿主退出前调用。 */
    void shutdown(void);

    /**
     * @brief 是否已经 startWriter / 创建过 sink
     */
    bool isInitialized(void) const;

    /**
     * @brief 非 const：引擎可 updateSimulation
     */
    LogContext &context(void);
    /**
     * @brief const：只读采集
     */
    const LogContext &context(void) const;

    /**
     * @brief 运行时改全局阈值
     */
    void setLevel(LogLevel level);
    /**
     * @brief 运行时改某一类阈值；Off 表示改回继承全局
     */
    void setCategoryLevel(LogCategory category, LogLevel level);
    /**
     * @brief 当前全局阈值
     */
    LogLevel level(void) const;
    /**
     * @brief 某类别有效阈值（未设置则返回全局）
     */
    LogLevel categoryLevel(LogCategory category) const;
    /**
     * @brief 过滤：未初始化时 Info 及以上仍允许，避免启动早期丢日志
     */
    bool shouldLog(LogLevel level, LogCategory category) const;

    /**
     * @brief 追加自定义输出（写线程回调）
     */
    void addSink(const std::shared_ptr<ILogSink> &sink);
    /**
     * @brief 替换数据库索引实现（达梦接入时用）
     */
    void setDatabaseSink(const std::shared_ptr<DatabaseSink> &sink);
    /**
     * @brief 当前索引 sink，可能为空
     */
    std::shared_ptr<DatabaseSink> databaseSink(void) const;
    /**
     * @brief 走数据库索引查询；无 sink 返回空
     */
    std::vector<LogIndexRecord> queryIndex(const LogQuery &query) const;
    /** @brief 按索引里的路径和偏移回读一行全文。没有索引或文件打不开时返回 false。 */
    bool readIndexDetail(const LogIndexRecord &index, std::string *outLine) const;
    /**
     * @brief 测试辅助：为 true 时写线程暂停取队列，用来把队列撑满并观察丢弃。
     * 生产路径保持 false。暂停期间 Fatal 仍走同步写。
     */
    void setWriterPaused(bool paused);

    /**
     * @brief 模块名走上下文
     */
    void log(LogLevel level, LogCategory category, const std::string &message);
    /**
     * @brief 显式指定模块名
     */
    void log(LogLevel level, LogCategory category, const std::string &module,
             const std::string &message);
    /**
     * @brief 已填好的记录直接入队/写出
     */
    void submit(const LogRecord &record);

    /**
     * @brief SYSTEM + Trace
     */
    void trace(const std::string &message);
    /**
     * @brief SYSTEM + Debug
     */
    void debug(const std::string &message);
    /**
     * @brief SYSTEM + Info
     */
    void info(const std::string &message);
    /**
     * @brief SYSTEM + Warn
     */
    void warn(const std::string &message);
    /**
     * @brief SYSTEM + Error
     */
    void error(const std::string &message);
    /**
     * @brief SYSTEM + Fatal（同步写+flush）
     */
    void fatal(const std::string &message);

    /**
     * @brief 指定类别的 Info
     */
    void info(LogCategory category, const std::string &message);
    /**
     * @brief 指定类别的 Warn
     */
    void warn(LogCategory category, const std::string &message);
    /**
     * @brief 指定类别的 Error
     */
    void error(LogCategory category, const std::string &message);

    /**
     * @brief 立刻刷所有 sink，不停止写线程
     */
    void flush(void);

private:
    /**
     * @brief 单例构造：分配 Impl
     */
    SimLogger(void);
    /**
     * @brief 析构：shutdown 再 delete Impl
     */
    ~SimLogger(void);
    /**
     * @brief 禁止拷贝，保证全局只有一份写线程
     */
    SimLogger(const SimLogger &);
    /**
     * @brief 禁止赋值
     */
    SimLogger &operator=(const SimLogger &);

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
    /**
     * @brief 宏展开成 LogStream(level, 可选 category, 可选 module)
     * 空指针当成“不覆盖模块名”
     */
    explicit LogStream(LogLevel level,
                       LogCategory category = LogCategory::System,
                       const char *module = nullptr)
        : enabled_(SimLogger::instance().shouldLog(level, category)),  // 先问阈值，避免无谓拼字符串
          level_(level),                                               // 析构时原样交给 log()
          category_(category),                                         // 析构时原样交给 log()
          module_(module ? module : "") {
        if (enabled_) {                                                // 只有真正会输出才分配流
            stream_.reset(new std::ostringstream());                   // C++14：不用 make_unique
        }
    }

    /**
     * @brief 允许返回临时对象（宏展开的右值）
     * 流所有权挪过来，避免析构时提交两次
     */
    LogStream(LogStream &&other)
        : enabled_(other.enabled_),
          level_(other.level_),
          category_(other.category_),
          module_(other.module_),
          stream_(std::move(other.stream_)) {
        other.enabled_ = false;                  // 源对象析构时不再 submit
    }

    ~LogStream(void) {
        if ((enabled_) && (stream_)) {               // 被移动走的对象 enabled_ 已是 false
            SimLogger::instance().log(level_, category_, module_, stream_->str());  // 语句结束才真正入队
        }
    }

    /**
     * @brief 任意可写入 ostream 的类型
     */
    template <typename T>
    LogStream &operator<<(const T &value) {
        if ((enabled_) && (stream_)) {               // 被过滤掉则完全不拼接，减少仿真热路径开销
            (*stream_) << value;
        }
        return *this;                            // 支持连续 << a << b
    }

    /**
     * @brief 支持 std::endl / std::flush
     */
    LogStream &operator<<(std::ostream &(*manip)(std::ostream &)) {
        if ((enabled_) && (stream_) && (manip)) {
            (*stream_) << manip;
        }
        return *this;
    }

private:
    /**
     * @brief 禁止拷贝：两个对象析构会打两条相同日志
     */
    LogStream(const LogStream &);
    /**
     * @brief 禁止赋值
     */
    LogStream &operator=(const LogStream &);

    bool enabled_;                               // 本条是否过了等级过滤
    LogLevel level_;                             // 本条等级
    LogCategory category_;                       // 本条类别
    std::string module_;                         // 可选模块覆盖；空串表示走上下文
    std::unique_ptr<std::ostringstream> stream_; // 延迟分配的拼接缓冲
};

}  // namespace simlogger

/** 统一宏：业务与插件一律走这里，不要写 spdlog::info。可变参数可省略，或传类别、再加模块名。 */
#define SIM_TRACE(...) (::simlogger::LogStream(::simlogger::LogLevel::Trace, ##__VA_ARGS__))
#define SIM_DEBUG(...) (::simlogger::LogStream(::simlogger::LogLevel::Debug, ##__VA_ARGS__))
#define SIM_INFO(...) (::simlogger::LogStream(::simlogger::LogLevel::Info, ##__VA_ARGS__))
#define SIM_WARN(...) (::simlogger::LogStream(::simlogger::LogLevel::Warn, ##__VA_ARGS__))
#define SIM_ERROR(...) (::simlogger::LogStream(::simlogger::LogLevel::Error, ##__VA_ARGS__))
#define SIM_FATAL(...) (::simlogger::LogStream(::simlogger::LogLevel::Fatal, ##__VA_ARGS__))

/** @brief 进入作用域时记下模块名，离开时恢复。默认类别为 Model。 */
#define SIM_LOG_SCOPE(module) \
    ::simlogger::LogScope SIMENGINE_LOG_SCOPE_INSTANCE_((module), ::simlogger::LogCategory::Model)
/** @brief 与 SIM_LOG_SCOPE 相同，但类别由调用方传入。 */
#define SIM_LOG_SCOPE_C(module, category) \
    ::simlogger::LogScope SIMENGINE_LOG_SCOPE_INSTANCE_((module), (category))
