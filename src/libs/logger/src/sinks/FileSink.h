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
#include <string>  // 日期目录路径

namespace spdlog {
class logger;  // 前置声明：头文件不 include spdlog，缩短编译依赖、避免泄漏
}

namespace simlogger {

class FileSink : public ILogSink {
public:
    explicit FileSink(const LoggerConfig &config);  // 创建根目录并打开当天三个 logger
    ~FileSink();                                    // flush 后让 shared_ptr 释放 spdlog logger

    void write(const LogRecord &record, const std::string &formatted) override;  // 按等级/类别分流写入
    void flush() override;                                                       // 三个文件都刷盘
    const char *name() const override { return "file"; }                         // 后端标识

    std::string lastFilePath() const { return lastFilePath_; }    // 供 DatabaseSink 记录 file_path
    uint64_t lastFileOffset() const { return lastFileOffset_; }   // 本行写入前的文件大小

private:
    FileSink(const FileSink &);             // 禁止拷贝：三个 spdlog logger 不能共享所有权语义混乱
    FileSink &operator=(const FileSink &);  // 禁止赋值

    void ensureDate(uint64_t timestampMs);                 // 跨天则归档旧目录并重开 logger
    void openLoggersForDate(const std::string &dateDir);   // 为 YYYY-MM-DD 创建三个 rotating logger
    void archiveOldDirectories(const std::string &today);  // 把超期日期目录 rename 到 archive/

    LoggerConfig config_;                              // 根目录、滚动大小、保留天数
    std::string currentDate_;                          // 当前已打开的日期，避免每条日志都重开文件
    std::string currentDir_;                           // config/logs/YYYY-MM-DD
    std::shared_ptr<spdlog::logger> runtimeLogger_;    // 全量 runtime.log
    std::shared_ptr<spdlog::logger> errorLogger_;      // WARN+ error.log
    std::shared_ptr<spdlog::logger> securityLogger_;   // SECURITY security.log
    std::string lastFilePath_;                         // 最近一次写入的 runtime.log 路径
    uint64_t lastFileOffset_;                          // 最近一次写入前的偏移
};

}  // namespace simlogger
