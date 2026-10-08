#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file LogRecord.h
 * @brief 结构化日志记录。这是整条流水线的唯一数据单元。
 *
 * 业务调用 SIM_INFO()/SimLogger::info() 时只提供 message、level、category，以及可选 module。
 * LogContext::capture() 会自动补齐仿真时间、事件号、线程 ID、墙钟时间戳。
 * 写线程拿到本结构后：格式化成一行文本 → FileSink/ConsoleSink →（可选）数据库索引。
 */

#include "simlogger/LogLevel.h"  // 需要 LogLevel 枚举

#include <cstdint>  // uint64_t：编号、事件号、毫秒时间戳
#include <string>   // 类别/消息/模块/线程 ID 都用 std::string，C++14 可移植

namespace simlogger {

/**
 * @brief 一条完整日志。
 * 业务只填 message / level / category / module，其余由采集器补齐，调用方不必手填。
 */
struct LogRecord {
    uint64_t id = 0;                     // 进程内单调递增编号，initialize 后由 nextId 原子分配
    LogLevel level = LogLevel::Info;     // 本条等级；未指定时默认 Info
    std::string category;                // 类别文本，如 SYSTEM / EVENT / MODEL（已转字符串，便于落盘）
    std::string message;                 // 业务文本正文
    std::string module;                  // 来源模块全路径，如 Aircraft01.Radar；空则格式化成 "-"
    double simTime = 0.0;                // 当前仿真时间（秒），由引擎 updateSimulation 写入
    uint64_t eventId = 0;                // 当前离散事件号（OMNeT 事件或总线序号）
    std::string threadId;                // 提交本条日志的线程标识（Windows 用 GetCurrentThreadId）
    uint64_t timestamp = 0;              // 墙钟毫秒时间戳（Unix epoch），用于日期目录与检索
};

}  // namespace simlogger
