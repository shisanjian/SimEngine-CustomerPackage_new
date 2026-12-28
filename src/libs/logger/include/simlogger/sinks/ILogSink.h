#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file ILogSink.h
 * @brief 自定义输出扩展点。业务通过 SimLogger::addSink 注册，禁止直接使用 spdlog sink。
 *
 * 写线程会依次调用：FileSink → ConsoleSink → extraSinks → DatabaseSink。
 * 实现必须线程安全，或保证只被唯一写线程调用（内置 sink 都是后者）。
 */

#include "simlogger/Export.h"     // 跨 DLL 导出接口
#include "simlogger/LogRecord.h"  // write() 的第一条参数

#include <string>  // 已格式化的一行文本

namespace simlogger {

/** @brief 日志输出后端接口。由 Logger 写线程回调。 */
class SIMLOGGER_API ILogSink {
public:
    /**
     * @brief 虚析构：通过基类指针 delete 派生类时走派生析构
     */
    virtual ~ILogSink(void) {}

    /** @brief 输出一条已格式化的记录。record 是结构化字段，formatted 是即将落盘的整行文本。 */
    virtual void write(const LogRecord &record, const std::string &formatted) = 0;

    /** @brief 刷盘/刷控制台。Fatal 和 shutdown 时会调用，保证进程退出前落盘。 */
    virtual void flush(void) = 0;

    /** @brief 后端名称，如 console / file / database，便于排查“日志打到哪了”。 */
    virtual const char *name(void) const = 0;
};

}  // namespace simlogger
