#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file LogFormatter.h
 * @brief 日志文本格式化、消息校验和、当前线程 ID。仅 logger 内部使用。
 */

#include "simlogger/LogLevel.h"   // toString(level)
#include "simlogger/LogRecord.h"  // formatLogRecord 的输入

#include <string>  // 返回的一行文本 / 十六进制校验和 / 线程 ID 字符串

namespace simlogger {

/**
 * @brief 固定 key=value 行，便于 grep / 后续入库
 */
std::string formatLogRecord(const LogRecord &record);
/**
 * @brief 64 位 FNV-1a，写入索引 checksum 字段
 */
std::string checksumFnv1a(const std::string &text);
/**
 * @brief Windows 用 GetCurrentThreadId，其它平台用 std::thread::id
 */
std::string currentThreadId(void);

}  // namespace simlogger
