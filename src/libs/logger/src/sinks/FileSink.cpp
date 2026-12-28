/**
 * @file FileSink.cpp
 * @brief 按日期分子目录、按大小滚动的文件输出。内部封装 spdlog rotating_file_sink。
 *
 * config/logs/YYYY-MM-DD/runtime.log | error.log | security.log
 * 超期日期目录移入 config/logs/archive/。
 *
 * 使用 rotating_file_sink_st（单线程）加上本类的 mu_。
 * submit 在未启用异步、Fatal，或队列拒收 Error 时，会在调用线程上直接 dispatch。
 * 于是主线程和总线线程池可以同时进入 write()。可变状态和三个 spdlog logger 都在 mu_ 下访问。
 * set_pattern("%v")：spdlog 不再套自己的时间/等级前缀，整行就是我们 formatLogRecord 的文本。
 */

#include "sinks/FileSink.h"  // 本类声明
#include "PathUtil.h"        // 建目录、列目录、日期格式化、文件大小
#include "simlogger/LogMaintenance.h"  // 过期目录归档，以及 archive 超期删除

#include <spdlog/logger.h>                      // spdlog::logger
#include <spdlog/sinks/rotating_file_sink.h>    // 按大小滚动
#include <spdlog/spdlog.h>                      // level 枚举

namespace simlogger {
namespace {  // 仅本 cpp 可见的 spdlog 适配，避免把 spdlog 类型漏到别的翻译单元

/** @brief SimLogger 等级 → spdlog 等级。Fatal 对应 critical。 */
spdlog::level::level_enum toSpdlogLevel(LogLevel level) {
    switch (level) {
        case LogLevel::Trace:
            return spdlog::level::trace;
        case LogLevel::Debug:
            return spdlog::level::debug;
        case LogLevel::Info:
            return spdlog::level::info;
        case LogLevel::Warn:
            return spdlog::level::warn;
        case LogLevel::Error:
            return spdlog::level::err;
        case LogLevel::Fatal:
            return spdlog::level::critical;
        default:
            return spdlog::level::info;  // 未知等级当 Info，避免静默丢
    }
}

/**
 * @brief 创建一个按大小滚动的 spdlog logger。
 * _st：单线程 sink。并发由 FileSink::mu_ 挡住，不必换成 mt 版本。
 */
std::shared_ptr<spdlog::logger> makeRotatingLogger(const std::string &name,
                                                   const std::string &path,
                                                   std::size_t maxSize,
                                                   std::size_t maxFiles) {
    std::shared_ptr<spdlog::sinks::rotating_file_sink_st> sink =
        std::make_shared<spdlog::sinks::rotating_file_sink_st>(path, maxSize, maxFiles);  // 超 maxSize 滚到 .1 .2 ...
    std::shared_ptr<spdlog::logger> logger = std::make_shared<spdlog::logger>(name, sink);
    logger->set_pattern("%v");                    // 只输出我们传入的 formatted 整行
    logger->set_level(spdlog::level::trace);      // 过滤已在 SimLogger::shouldLog 做完，这里全放行
    logger->flush_on(spdlog::level::err);         // ERROR 及以上立刻刷盘
    return logger;
}

}  // namespace

FileSink::FileSink(const LoggerConfig &config)
    : config_(config), lastFileOffset_(0) {
    pathutil::mkdirRecursive(config_.logDirectory);     // 确保 config/logs 存在
    std::lock_guard<std::mutex> lock(mu_);              // ensureDate 要求调用方已持锁；构造期间没有别的线程
    ensureDate(pathutil::nowMilliseconds());            // 按今天打开三个文件
}

FileSink::~FileSink(void) {
    flush();  // 析构前刷盘，避免最后几行留在 spdlog 缓冲
}

/** @brief 跨天或启动时：先把过期日期目录搬进 archive，再删掉 archive 里更老的目录。 */
void FileSink::archiveOldDirectories(const std::string &today) {
    archiveExpiredDateDirs(config_.logDirectory, today, config_.archiveDays);  // 搬目录，不复制内容
    purgeExpiredArchive(config_.logDirectory, today, config_.purgeArchiveDays);  // 只删 archive 里超期的
}

/** @brief 切换日期：先 flush 旧 logger，再为新日期目录创建三个滚动文件。 */
void FileSink::openLoggersForDate(const std::string &dateDir) {
    flushLocked();                                      // 已持 mu_，不能再调 flush()，否则自锁
    currentDir_ = pathutil::join(config_.logDirectory, dateDir);
    pathutil::mkdirRecursive(currentDir_);              // config/logs/YYYY-MM-DD
    runtimeLogger_ = makeRotatingLogger(
        "sim_runtime", pathutil::join(currentDir_, "runtime.log"),
        config_.maxFileSizeBytes, config_.maxFilesPerDay);
    errorLogger_ = makeRotatingLogger(
        "sim_error", pathutil::join(currentDir_, "error.log"),
        config_.maxFileSizeBytes, config_.maxFilesPerDay);
    securityLogger_ = makeRotatingLogger(
        "sim_security", pathutil::join(currentDir_, "security.log"),
        config_.maxFileSizeBytes, config_.maxFilesPerDay);
}

/** @brief 若日期没变且 logger 已打开则快速返回；跨天则归档并重开。 */
void FileSink::ensureDate(uint64_t timestampMs) {
    const std::string date = pathutil::formatDate(timestampMs);
    if ((date == currentDate_) && (runtimeLogger_)) {
        return;                                         // 同一天，文件句柄继续用
    }
    currentDate_ = date;
    archiveOldDirectories(date);                        // 先搬走过期目录
    openLoggersForDate(date);                           // 再打开今天的三个文件
}

void FileSink::write(const LogRecord &record, const std::string &formatted) {
    std::lock_guard<std::mutex> lock(mu_);
    writeLocked(record, formatted);
}

void FileSink::writeLocked(const LogRecord &record, const std::string &formatted) {
    ensureDate(record.timestamp == 0 ? pathutil::nowMilliseconds() : record.timestamp);  // 无时间戳则用现在
    lastFilePath_ = pathutil::join(currentDir_, "runtime.log");  // 索引默认指向全量文件
    lastFileOffset_ = pathutil::fileSize(lastFilePath_);         // 写之前的大小 = 本行起始偏移

    if (runtimeLogger_) {
        runtimeLogger_->log(toSpdlogLevel(record.level), formatted);  // 全量通道
    }
    if ((record.level >= LogLevel::Warn) && (errorLogger_)) {
        errorLogger_->log(toSpdlogLevel(record.level), formatted);    // 警告及以上再写一份
    }
    if ((record.category == toString(LogCategory::Security)) && (securityLogger_)) {
        securityLogger_->log(toSpdlogLevel(record.level), formatted);  // 安全审计单独通道
    }
}

void FileSink::flush(void) {
    std::lock_guard<std::mutex> lock(mu_);
    flushLocked();
}

void FileSink::flushLocked(void) {
    if (runtimeLogger_) {
        runtimeLogger_->flush();
    }
    if (errorLogger_) {
        errorLogger_->flush();
    }
    if (securityLogger_) {
        securityLogger_->flush();
    }
}

}  // namespace simlogger
