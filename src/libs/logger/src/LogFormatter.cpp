/**
 * @file LogFormatter.cpp
 * @brief 结构化日志文本与校验和。格式固定为 key=value，便于检索和后续解析。
 *
 * 一行示例：
 * time=2026-09-16 13:00:00 simTime=1.250 module=Aircraft01.Radar eventId=42 level=INFO category=MODEL thread=1234 message=scan start
 */

#include "LogFormatter.h"  // 本编译单元声明
#include "PathUtil.h"      // formatDateTime：墙钟转可读字符串

#include <iomanip>  // setprecision / setw / setfill / hex
#include <sstream>  // ostringstream 拼行
#include <thread>   // POSIX 分支：std::this_thread::get_id

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // 缩小 windows.h
#endif
#ifndef NOMINMAX
#define NOMINMAX             // 避免 min/max 宏
#endif
#include <windows.h>         // GetCurrentThreadId
#endif

namespace simlogger {

/** 把 LogRecord 格式化成一行固定字段文本。空模块/类别/线程用 "-" 占位，避免列错位。 */
std::string formatLogRecord(const LogRecord &record) {
    std::ostringstream oss;  // 按插入顺序拼出一整行
    oss << "time=" << pathutil::formatDateTime(record.timestamp)                         // 墙钟可读时间
        << " simTime=" << std::fixed << std::setprecision(3) << record.simTime           // 仿真秒，固定 3 位小数
        << " module=" << (record.module.empty() ? "-" : record.module)                   // 无模块名时占位
        << " eventId=" << record.eventId                                                 // 离散事件号
        << " level=" << toString(record.level)                                           // TRACE/DEBUG/...
        << " category=" << (record.category.empty() ? "-" : record.category)             // SYSTEM/MODEL/...
        << " thread=" << (record.threadId.empty() ? "-" : record.threadId)               // 提交线程
        << " message=" << record.message;                                                // 业务正文放最后，允许含空格
    return oss.str();
}

/**
 * 64 位 FNV-1a。用于索引表 checksum，检测消息是否被改过。
 * 偏移量和质数是 FNV-1a 标准常数，不要改，否则旧索引对不上。
 */
std::string checksumFnv1a(const std::string &text) {
    uint64_t hash = 14695981039346656037ULL;              // FNV-1a 64 位 offset basis
    for (std::size_t i = 0; i < text.size(); ++i) {       // 按字节吸收
        hash ^= (static_cast<unsigned char>(text[i]));      // 先异或当前字节（避免 char 符号扩展）
        hash *= 1099511628211ULL;                         // 再乘 FNV prime
    }
    std::ostringstream oss;
    oss << std::hex << std::nouppercase << std::setfill('0') << std::setw(16) << hash;  // 固定 16 位小写十六进制
    return oss.str();
}

/** 当前线程标识。Windows 用稳定的 DWORD tid；其它平台把 thread::id 打成字符串。 */
std::string currentThreadId(void) {
#if defined(_WIN32)
    return std::to_string(static_cast<unsigned long>(GetCurrentThreadId()));  // 数字 tid，跨 DLL 一致
#else
    std::ostringstream oss;
    oss << std::this_thread::get_id();  // 实现定义的可读形式，足够区分线程
    return oss.str();
#endif
}

}  // namespace simlogger
