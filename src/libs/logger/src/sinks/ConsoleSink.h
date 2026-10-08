#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file ConsoleSink.h
 * @brief 控制台输出。内部使用 spdlog color sink，对外不暴露 spdlog 类型。
 *
 * 只被 Logger 写线程调用，因此内部用 stdout_color_sink_st（单线程）。
 */

#include "simlogger/sinks/ILogSink.h"  // write/flush/name

#include <memory>  // shared_ptr<spdlog::logger>
#include <string>  // formatted 行（基类已含，此处为完整性保留）

namespace spdlog {
class logger;  // 前置声明，头文件不 include spdlog
}

namespace simlogger {

class ConsoleSink : public ILogSink {
public:
    ConsoleSink();   // 创建带颜色的 stdout logger，pattern 为 %v
    ~ConsoleSink();  // 析构时 flush

    void write(const LogRecord &record, const std::string &formatted) override;  // 按等级着色输出
    void flush() override;
    const char *name() const override { return "console"; }

private:
    ConsoleSink(const ConsoleSink &);             // 禁止拷贝
    ConsoleSink &operator=(const ConsoleSink &);  // 禁止赋值

    std::shared_ptr<spdlog::logger> logger_;  // 内部 spdlog 对象，业务看不到
};

}  // namespace simlogger
