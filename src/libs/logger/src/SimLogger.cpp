/**
 * @file SimLogger.cpp
 * @brief 统一日志门面实现：采集上下文、入异步队列、由写线程交给文件/控制台及数据库索引。
 *
 * 数据路径：
 *   业务线程 → LogRecord Queue → Logger Writer Thread → File / Console / extraSinks / Database
 *
 * 插件与模型共享本 DLL 单例，禁止再创建独立 logger。
 * spdlog 只在本 cpp 与 FileSink/ConsoleSink 里出现，不会泄漏到公共头文件。
 */

#include "simlogger/SimLogger.h"  // 公共门面
#include "simlogger/PerfStats.h"  // 队列满丢弃时计入性能快照

#include "AsyncLogQueue.h"        // 异步队列
#include "LogFormatter.h"         // formatLogRecord
#include "sinks/ConsoleSink.h"    // 控制台（内部封装 spdlog）
#include "sinks/FileSink.h"       // 滚动文件（内部封装 spdlog）

#include <spdlog/spdlog.h>        // shutdown() 时释放 spdlog 全局注册表

#include <atomic>   // started / 等级 / 下一条 id
#include <chrono>   // 写线程暂停时的短睡眠
#include <memory>   // unique_ptr / shared_ptr
#include <mutex>    // initialize 与 extraSinks
#include <thread>   // 后台写线程
#include <vector>   // extraSinks 快照

namespace simlogger {

/** 真正的运行时状态。头文件只持 Impl*，所以业务编译单元看不到队列和 spdlog。 */
class SimLogger::Impl {
public:
    Impl(void)
        : started(false),          // 尚未 initialize
          stopping(false),         // 写线程未要求退出
          writerPaused(false),     // 生产路径不暂停写线程
          nextId(1),               // 第一条日志 id 从 1 开始
          globalLevel(static_cast<int>(LogLevel::Info)),  // 默认 Info
          fileSink(),              // 空，initialize 时按配置创建
          consoleSink(),
          dbSink() {
        for (int i = 0; i < kLogCategoryCount; ++i) {
            categoryLevel[i].store(-1);  // -1 表示“未单独配置，使用 globalLevel”
        }
    }

    ~Impl(void) {
        stopWriter();  // 析构兜底：即使忘记 shutdown 也要停写线程，避免 std::thread 析构 terminate
    }

    /** @brief 把配置里的全局/分类阈值刷进原子变量，可在已启动后再次调用（插件误 initialize 时只更新等级）。 */
    void applyLevels(const LoggerConfig &config) {
        globalLevel.store(static_cast<int>(config.globalLevel));
        for (int i = 0; i < kLogCategoryCount; ++i) {
            const LogLevel configured = config.categoryLevels[i];
            if (configured == LogLevel::Off) {
                categoryLevel[i].store(-1);  // Off 在配置里表示继承全局，不是把该类别关掉
            } else {
                categoryLevel[i].store(static_cast<int>(configured));
            }
        }
    }

    /** @brief level 数值 >= 阈值才输出；阈值若是 Off(6) 则全部丢弃。 */
    bool shouldLog(LogLevel level, LogCategory category) const {
        const int lv = static_cast<int>(level);
        int threshold = categoryLevel[categoryIndex(category)].load();
        if (threshold < 0) {                                 // 该类别未单独设置
            threshold = globalLevel.load();
        }
        return (lv >= threshold) && (threshold < static_cast<int>(LogLevel::Off));
    }

    /** @brief 启动唯一写线程。调用前须已创建 queue。 */
    void startWriter(void) {
        stopping.store(false);
        writer = std::thread(&Impl::writerLoop, this);  // 成员函数作为线程入口
    }

    /** @brief 通知停止、等写线程把队列抽空、再 flush 所有 sink。 */
    void stopWriter(void) {
        stopping.store(true);
        if (queue) {
            queue->stop();              // 唤醒 pop，让循环能看到 stopping
        }
        if (writer.joinable()) {
            writer.join();              // 等写线程函数返回，避免 detach 后访问已销毁 Impl
        }
        flushSinks();                   // 最后再刷一次，防止尾巴在缓冲里
    }

    /** @brief 写线程主循环：50ms 超时 pop，有数据就 dispatch；停止且队列空则退出。 */
    void writerLoop(void) {
        while (true) {
            if (writerPaused.load()) {   // 测试把写线程按住，队列才会在调用线程上被撑满
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if ((stopping.load()) && ((!(queue)) || (queue->empty()))) {
                    break;               // 暂停中收到停止，且队列已空，仍然退出
                }
                if (stopping.load()) {
                    writerPaused.store(false);  // 停止时不再卡住，把剩下的写完
                } else {
                    continue;
                }
            }
            LogRecord record;
            const bool got = queue && queue->pop(&record, 50);  // 超时让循环有机会检查 stopping
            if (got) {
                dispatch(record);       // 真正写文件/控制台/索引
                continue;
            }
            if ((stopping.load()) && ((!(queue)) || (queue->empty()))) {
                break;                  // 没有残留了，安全退出
            }
        }
        flushSinks();                   // 退出前刷盘
    }

    /**
     * @brief 把一条记录送到所有后端。顺序：文件 → 控制台 → 自定义 sink → 数据库索引。
     * 数据库在文件之后，才能拿到 FileSink 回填的 path/offset。
     */
    void dispatch(const LogRecord &record) {
        const std::string formatted = formatLogRecord(record);  // 统一文本，所有 sink 共用
        if (fileSink) {
            fileSink->write(record, formatted);
        }
        if (consoleSink) {
            consoleSink->write(record, formatted);
        }
        std::vector<std::shared_ptr<ILogSink> > extra;
        {
            std::lock_guard<std::mutex> lock(sinkMu);
            extra = extraSinks;          // 拷贝一份再回调，避免写过程中 addSink 把 vector 改崩
        }
        for (std::size_t i = 0; i < extra.size(); ++i) {
            if (extra[i]) {
                extra[i]->write(record, formatted);
            }
        }
        if (dbSink) {
            if (fileSink) {
                dbSink->setLastFileLocation(fileSink->lastFilePath(), fileSink->lastFileOffset());
            }
            dbSink->write(record, formatted);
        }
    }

    /** @brief 刷所有已知 sink。Fatal 和 shutdown 时调用。 */
    void flushSinks(void) {
        if (fileSink) {
            fileSink->flush();
        }
        if (consoleSink) {
            consoleSink->flush();
        }
        if (dbSink) {
            dbSink->flush();
        }
        std::vector<std::shared_ptr<ILogSink> > extra;
        {
            std::lock_guard<std::mutex> lock(sinkMu);
            extra = extraSinks;
        }
        for (std::size_t i = 0; i < extra.size(); ++i) {
            if (extra[i]) {
                extra[i]->flush();
            }
        }
    }

    /**
     * @brief 提交一条已编号的记录。
     * Fatal、关闭异步、或没有队列：调用线程同步 dispatch。
     * 普通异步：入队；ERROR 入队失败则降级同步写，避免错误日志被静默丢掉。
     */
    void submit(LogRecord record) {
        if (!(started.load())) {          // 尚未 initialize，直接丢弃（log() 会先懒初始化）
            return;
        }
        if ((record.level >= LogLevel::Fatal) || (!(config.asyncEnabled)) || (!(queue))) {
            dispatch(record);           // 同步写：Fatal 必须尽快落盘
            if (record.level >= LogLevel::Fatal) {
                flushSinks();           // Fatal 立刻刷，防止随后 abort 丢缓冲
            }
            return;
        }
        const bool mustKeep = record.level >= LogLevel::Error;
        if (!(queue->push(std::move(record), mustKeep))) {
            PerfStats::noteLogDropped();  // 没进队列：普通日志被丢，ERROR 下面还会同步写
            if (mustKeep) {
                dispatch(record);       // 队列拒收 ERROR：降级同步写出
            }
        }
    }

    std::atomic<bool> started;          // initialize 成功后为 true；shutdown 后为 false
    std::atomic<bool> stopping;         // 写线程退出标志
    std::atomic<bool> writerPaused;     // 测试暂停写线程；生产保持 false
    std::atomic<uint64_t> nextId;       // 单调 id
    std::atomic<int> globalLevel;       // 全局阈值（整数便于 atomic）
    std::atomic<int> categoryLevel[kLogCategoryCount];  // 每类阈值；-1=继承全局

    std::mutex initMu;                  // 保护 initialize/shutdown，防止并发起两套写线程
    std::mutex sinkMu;                  // 保护 extraSinks
    LoggerConfig config;                // 当前配置副本
    LogContext context;                 // 进程内唯一上下文
    std::unique_ptr<AsyncLogQueue> queue;           // 异步队列；关闭异步时为空
    std::thread writer;                 // 后台写线程
    std::shared_ptr<FileSink> fileSink;
    std::shared_ptr<ConsoleSink> consoleSink;
    std::shared_ptr<DatabaseSink> dbSink;
    std::vector<std::shared_ptr<ILogSink> > extraSinks;  // addSink 注册的扩展后端
};

/**
 * @brief 单例首次 instance() 时构造
 */
SimLogger::SimLogger(void) : impl_(new Impl()) {}

SimLogger::~SimLogger(void) {
    shutdown();   // 先停线程、关文件
    delete impl_;
    impl_ = nullptr;
}

/** @brief Meyers 单例：函数内 static，C++11 起线程安全初始化，进程结束时析构。 */
SimLogger &SimLogger::instance(void) {
    static SimLogger logger;
    return logger;
}

bool SimLogger::initialize(const LoggerConfig &config) {
    std::lock_guard<std::mutex> lock(impl_->initMu);  // 与 shutdown 互斥
    impl_->applyLevels(config);
    PerfStats::setReportOnFinish(config.logPerfStats);  // 已启动后再 initialize 也要能改这个开关
    if (impl_->started.load()) {
        // 插件再次调用时复用主日志系统，不创建第二套后端
        return true;
    }
    impl_->config = config;
    if (config.fileEnabled) {
        impl_->fileSink.reset(new FileSink(config));          // 滚动文件
    }
    if (config.consoleEnabled) {
        impl_->consoleSink.reset(new ConsoleSink());          // 彩色控制台
    }
    if (config.indexEnabled) {
        impl_->dbSink.reset(new MemoryDatabaseSink());        // 当前默认内存索引；达梦后续替换
    }
    if (config.asyncEnabled) {
        impl_->queue.reset(new AsyncLogQueue(config.queueCapacity, config.overflowPolicy));
        impl_->startWriter();                                 // 队列就绪后再起线程
    }
    impl_->started.store(true);
    return true;
}

void SimLogger::shutdown(void) {
    std::lock_guard<std::mutex> lock(impl_->initMu);
    if (!(impl_->started.load())) {       // 幂等：未启动或已关过
        return;
    }
    impl_->started.store(false);        // 先挡新的 submit
    impl_->stopWriter();                // 抽空队列并 join
    impl_->queue.reset();
    impl_->fileSink.reset();
    impl_->consoleSink.reset();
    impl_->dbSink.reset();
    impl_->extraSinks.clear();
    spdlog::shutdown();                 // 释放 spdlog 全局 logger 注册表，避免退出顺序问题
}

bool SimLogger::isInitialized(void) const {
    return impl_->started.load();
}

LogContext &SimLogger::context(void) {
    return impl_->context;
}

const LogContext &SimLogger::context(void) const {
    return impl_->context;
}

void SimLogger::setLevel(LogLevel level) {
    impl_->globalLevel.store(static_cast<int>(level));  // 立即生效，不必重启
}

void SimLogger::setCategoryLevel(LogCategory category, LogLevel level) {
    const int index = categoryIndex(category);
    if (level == LogLevel::Off) {
        impl_->categoryLevel[index].store(-1);          // 恢复继承全局
    } else {
        impl_->categoryLevel[index].store(static_cast<int>(level));
    }
}

LogLevel SimLogger::level(void) const {
    return static_cast<LogLevel>(impl_->globalLevel.load());
}

LogLevel SimLogger::categoryLevel(LogCategory category) const {
    const int value = impl_->categoryLevel[categoryIndex(category)].load();
    if (value < 0) {
        return level();                                  // 未单独配置则返回全局
    }
    return static_cast<LogLevel>(value);
}

bool SimLogger::shouldLog(LogLevel level, LogCategory category) const {
    if (!(impl_->started.load())) {
        return level >= LogLevel::Info;                  // 启动早期尚未 initialize：Info 以上先放行
    }
    return impl_->shouldLog(level, category);
}

void SimLogger::addSink(const std::shared_ptr<ILogSink> &sink) {
    if (!(sink)) {                                         // 空指针直接忽略
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->sinkMu);
    impl_->extraSinks.push_back(sink);
}

void SimLogger::setDatabaseSink(const std::shared_ptr<DatabaseSink> &sink) {
    impl_->dbSink = sink;                                // 允许换成 DamengDatabaseSink；可置空关闭索引
}

std::shared_ptr<DatabaseSink> SimLogger::databaseSink(void) const {
    return impl_->dbSink;
}

std::vector<LogIndexRecord> SimLogger::queryIndex(const LogQuery &query) const {
    if (!(impl_->dbSink)) {
        return std::vector<LogIndexRecord>();            // 未开索引时返回空，而不是抛异常
    }
    return impl_->dbSink->query(query);
}

bool SimLogger::readIndexDetail(const LogIndexRecord &index, std::string *outLine) const {
    if (!(impl_->dbSink)) {                                // 没挂索引就没有回读入口
        return false;
    }
    return impl_->dbSink->readDetail(index, outLine);   // 按 filePath + offset 读一行
}

void SimLogger::setWriterPaused(bool paused) {
    impl_->writerPaused.store(paused);                   // 写线程下一圈会看到
}

void SimLogger::log(LogLevel level, LogCategory category, const std::string &message) {
    log(level, category, std::string(), message);        // 空模块名 → capture 走上下文
}

void SimLogger::log(LogLevel level, LogCategory category, const std::string &module,
                    const std::string &message) {
    if (!(impl_->started.load())) {
        LoggerConfig config;                             // 使用缺省配置（config/logs、异步、文件开）
        initialize(config);                              // 懒初始化，避免业务先打日志宿主还没 initialize
    }
    if (!(shouldLog(level, category))) {
        return;                                          // 低于阈值：连 LogRecord 都不构造
    }
    LogRecord record = impl_->context.capture(level, category, message, module);
    record.id = impl_->nextId.fetch_add(1);              // 原子取号后 +1
    submit(record);
}

void SimLogger::submit(const LogRecord &record) {
    if (!(impl_->started.load())) {
        LoggerConfig config;
        initialize(config);                              // 直接 submit 时同样懒初始化
    }
    impl_->submit(record);
}

void SimLogger::trace(const std::string &message) {
    log(LogLevel::Trace, LogCategory::System, message);
}

void SimLogger::debug(const std::string &message) {
    log(LogLevel::Debug, LogCategory::System, message);
}

void SimLogger::info(const std::string &message) {
    log(LogLevel::Info, LogCategory::System, message);
}

void SimLogger::warn(const std::string &message) {
    log(LogLevel::Warn, LogCategory::System, message);
}

void SimLogger::error(const std::string &message) {
    log(LogLevel::Error, LogCategory::System, message);
}

void SimLogger::fatal(const std::string &message) {
    log(LogLevel::Fatal, LogCategory::System, message);
}

void SimLogger::info(LogCategory category, const std::string &message) {
    log(LogLevel::Info, category, message);
}

void SimLogger::warn(LogCategory category, const std::string &message) {
    log(LogLevel::Warn, category, message);
}

void SimLogger::error(LogCategory category, const std::string &message) {
    log(LogLevel::Error, category, message);
}

void SimLogger::flush(void) {
    if ((impl_->queue) && (!(impl_->writerPaused.load()))) {  // 先等写线程把队列取完，再刷文件缓冲
        for (int i = 0; (i < 200) && (!(impl_->queue->empty())); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    impl_->flushSinks();
}

}  // namespace simlogger
