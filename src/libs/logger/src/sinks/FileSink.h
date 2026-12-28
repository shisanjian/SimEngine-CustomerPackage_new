#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file FileSink.h
 * @brief 按日期分子目录、按大小滚动的文件输出。内部封装 spdlog，不出现在公共头文件中。
 *
 * 目录结构：
 *   config/logs/YYYY-MM-DD/runtime.log   全量
 *   config/logs/YYYY-MM-DD/error.log     WARN 及以上
 *   config/logs/YYYY-MM-DD/security.log  SECURITY 类别
 *   config/logs/archive/YYYY-MM-DD/      超期日期目录
 */

#include "simlogger/LogConfig.h"       // 滚动大小、保留天数、根目录
#include "simlogger/sinks/ILogSink.h"  // 继承 write/flush/name

#include <memory>  // shared_ptr<spdlog::logger>
#include <mutex>   // 串行化 write/flush 和 spdlog 单线程 sink
#include <string>  // 日期目录路径

namespace spdlog {
class logger;  // 前置声明：头文件不 include spdlog，缩短编译依赖、避免泄漏
}

namespace simlogger {

class FileSink : public ILogSink {
public:
    /**
     * @brief 创建根目录并打开当天三个 logger
     */
    explicit FileSink(const LoggerConfig &config);
    /**
     * @brief flush 后让 shared_ptr 释放 spdlog logger
     */
    virtual ~FileSink(void);

    /**
     * @brief 按等级/类别分流写入
     */
    virtual void write(const LogRecord &record, const std::string &formatted) override;
    /**
     * @brief 三个文件都刷盘
     */
    virtual void flush(void) override;
    /**
     * @brief 后端标识
     */
    virtual const char *name(void) const override { return "file"; }

    /**
     * @brief dispatch 在 write() 返回之后才取值，中间可能插入另一次 write，所以也要过锁。
     */
    std::string lastFilePath(void) const {
        std::lock_guard<std::mutex> lock(mu_);
        return lastFilePath_;
    }
    /**
     * @brief 本行写入前的文件大小
     */
    uint64_t lastFileOffset(void) const {
        std::lock_guard<std::mutex> lock(mu_);
        return lastFileOffset_;
    }

private:
    /**
     * @brief 禁止拷贝：三个 spdlog logger 不能共享所有权语义混乱
     */
    FileSink(const FileSink &);
    /**
     * @brief 禁止赋值
     */
    FileSink &operator=(const FileSink &);

    /**
     * @brief 已持 mu_
     */
    void writeLocked(const LogRecord &record, const std::string &formatted);
    /**
     * @brief 已持 mu_
     */
    void flushLocked(void);
    /**
     * @brief 跨天则归档旧目录并重开 logger；调用方已持 mu_
     */
    void ensureDate(uint64_t timestampMs);
    /**
     * @brief 为 YYYY-MM-DD 创建三个 rotating logger；调用方已持 mu_
     */
    void openLoggersForDate(const std::string &dateDir);
    /**
     * @brief 把超期日期目录 rename 到 archive/
     */
    void archiveOldDirectories(const std::string &today);

    LoggerConfig config_;                              // 根目录、滚动大小、保留天数
    std::string currentDate_;                          // 当前已打开的日期，避免每条日志都重开文件
    std::string currentDir_;                           // config/logs/YYYY-MM-DD
    std::shared_ptr<spdlog::logger> runtimeLogger_;    // 全量 runtime.log
    std::shared_ptr<spdlog::logger> errorLogger_;      // WARN+ error.log
    std::shared_ptr<spdlog::logger> securityLogger_;   // SECURITY security.log
    std::string lastFilePath_;                         // 最近一次写入的 runtime.log 路径
    uint64_t lastFileOffset_;                          // 最近一次写入前的偏移
    mutable std::mutex mu_;                            // 保护本类全部可变成员和三个 spdlog logger
};

}  // namespace simlogger
