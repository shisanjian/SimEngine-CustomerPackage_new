/**
 * @file ConsoleSink.cpp
 * @brief 控制台输出。内部使用 spdlog color sink，对外不暴露 spdlog 类型。
 *
 * set_pattern("%v")：控制台看到的就是 formatLogRecord 那一行，不再套 spdlog 默认前缀。
 * flush_on(warn)：警告及以上立刻刷 stdout，方便现场看错误。
 */

#include "sinks/ConsoleSink.h"  // 本类声明

#include <spdlog/logger.h>                   // spdlog::logger
#include <spdlog/sinks/stdout_color_sinks.h> // 带 ANSI/Win32 颜色的 stdout
#include <spdlog/spdlog.h>                   // level 枚举

namespace simlogger {
namespace {  // 等级映射仅本文件使用

/** @brief SimLogger 等级 → spdlog 等级，与 FileSink 保持一致。 */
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
            return spdlog::level::info;
    }
}

}  // namespace

ConsoleSink::ConsoleSink(void) {
    std::shared_ptr<spdlog::sinks::stdout_color_sink_st> sink =
        std::make_shared<spdlog::sinks::stdout_color_sink_st>();  // _st：仅写线程使用
    sink->set_pattern("%v");                                      // 原样输出 formatted
    logger_ = std::make_shared<spdlog::logger>("sim_console", sink);
    logger_->set_level(spdlog::level::trace);                     // 过滤在门面完成
    logger_->flush_on(spdlog::level::warn);                       // 警告立刻可见
}

ConsoleSink::~ConsoleSink(void) {
    if (logger_) {
        logger_->flush();  // 退出时不要丢控制台缓冲
    }
}

void ConsoleSink::write(const LogRecord &record, const std::string &formatted) {
    if (!(logger_)) {        // 防御：构造失败或被提前释放
        return;
    }
    logger_->log(toSpdlogLevel(record.level), formatted);  // 颜色由 spdlog 按等级选择
}

void ConsoleSink::flush(void) {
    if (logger_) {
        logger_->flush();
    }
}

}  // namespace simlogger
