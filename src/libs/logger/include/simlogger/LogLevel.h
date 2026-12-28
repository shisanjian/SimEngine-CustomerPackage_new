#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file LogLevel.h
 * @brief 统一日志等级与类别。
 *
 * 等级（LogLevel）用于过滤：数值越大越严重，低于阈值的记录直接丢弃、不入队。
 * 类别（LogCategory）用于分通道：可按 SYSTEM/EVENT/MODEL 等单独设阈值，
 * 也用于文件分流（如 SECURITY 额外写入 security.log）和后续数据库索引。
 */

#include <string>  // logLevelFromString / logCategoryFromString 需要 std::string

namespace simlogger {  // 全部日志类型都放在本命名空间，避免与业务枚举重名

/** @brief 日志等级，数值越大越严重。shouldLog 用整数比较：level >= threshold 才输出。 */
enum class LogLevel {
    Trace = 0,  // 最细粒度跟踪（循环内、字段级），默认通常关闭
    Debug = 1,  // 调试信息（模型内部状态），开发时常用
    Info = 2,   // 正常运行信息（初始化完成、插件加载）
    Warn = 3,   // 可恢复异常或可疑状态，会同时写入 error.log
    Error = 4,  // 错误；异步队列满时尽量保留，不轻易丢弃
    Fatal = 5,  // 致命错误；走同步写出并立即 flush，避免进程退出丢日志
    Off = 6     // 关闭输出。在 categoryLevels 里还表示“未单独配置，继承全局阈值”
};

/**
 * @brief 日志类别。可按类别设置独立阈值，例如 MODEL=DEBUG、EVENT=WARN。
 * 枚举值连续从 0 开始，可直接作为 categoryLevels[] 下标。
 */
enum class LogCategory {
    System = 0,    // 宿主、框架、引擎生命周期
    Event = 1,     // 离散事件调度相关
    Time = 2,      // 仿真时间推进相关
    Plugin = 3,    // 插件加载/卸载/调用
    Model = 4,     // 仿真模型内部
    Security = 5,  // 安全审计；FileSink 会额外写入 security.log
    Database = 6   // 数据库索引/达梦接入相关（当前多为占位）
};

/** @brief 类别个数。用于数组长度和下标越界检查，不要当成对外业务枚举值。 */
const int kLogCategoryCount = 7;

/** @brief 等级转固定大写字符串，写入日志文本的 level= 字段。未知值回退 INFO。 */
inline const char *toString(LogLevel level) {
    switch (level) {                 // 按枚举分支返回稳定英文标签，便于检索
        case LogLevel::Trace:
            return "TRACE";
        case LogLevel::Debug:
            return "DEBUG";
        case LogLevel::Info:
            return "INFO";
        case LogLevel::Warn:
            return "WARN";
        case LogLevel::Error:
            return "ERROR";
        case LogLevel::Fatal:
            return "FATAL";
        case LogLevel::Off:
            return "OFF";
        default:                     // 防御：非法强制转型时仍给出可用字符串
            return "INFO";
    }
}

/** @brief 配置字符串转等级。大小写都认；无法识别时回退 Info，避免误关日志。 */
inline LogLevel logLevelFromString(const std::string &text) {
    if ((text == "TRACE") || (text == "trace")) {           // 跟踪
        return LogLevel::Trace;
    }
    if ((text == "DEBUG") || (text == "debug")) {           // 调试
        return LogLevel::Debug;
    }
    if ((text == "INFO") || (text == "info")) {             // 信息
        return LogLevel::Info;
    }
    if ((text == "WARN") || (text == "warn") || (text == "WARNING") || (text == "warning")) {  // 警告，兼容 WARNING
        return LogLevel::Warn;
    }
    if ((text == "ERROR") || (text == "error")) {           // 错误
        return LogLevel::Error;
    }
    if ((text == "FATAL") || (text == "fatal")) {           // 致命
        return LogLevel::Fatal;
    }
    if ((text == "OFF") || (text == "off")) {               // 关闭
        return LogLevel::Off;
    }
    return LogLevel::Info;  // 无法识别时用 Info，宁可多打也不静默
}

/** @brief 类别转固定大写字符串，写入日志文本的 category= 字段。未知值回退 SYSTEM。 */
inline const char *toString(LogCategory category) {
    switch (category) {
        case LogCategory::System:
            return "SYSTEM";
        case LogCategory::Event:
            return "EVENT";
        case LogCategory::Time:
            return "TIME";
        case LogCategory::Plugin:
            return "PLUGIN";
        case LogCategory::Model:
            return "MODEL";
        case LogCategory::Security:
            return "SECURITY";
        case LogCategory::Database:
            return "DATABASE";
        default:                     // 防御：非法值仍归到系统通道
            return "SYSTEM";
    }
}

/** @brief 配置字符串转类别。大小写都认；无法识别时回退 System。 */
inline LogCategory logCategoryFromString(const std::string &text) {
    if ((text == "SYSTEM") || (text == "system")) {
        return LogCategory::System;
    }
    if ((text == "EVENT") || (text == "event")) {
        return LogCategory::Event;
    }
    if ((text == "TIME") || (text == "time")) {
        return LogCategory::Time;
    }
    if ((text == "PLUGIN") || (text == "plugin")) {
        return LogCategory::Plugin;
    }
    if ((text == "MODEL") || (text == "model")) {
        return LogCategory::Model;
    }
    if ((text == "SECURITY") || (text == "security")) {
        return LogCategory::Security;
    }
    if ((text == "DATABASE") || (text == "database")) {
        return LogCategory::Database;
    }
    return LogCategory::System;  // 无法识别时归到系统类别
}

/**
 * @brief 类别 → 数组下标。越界时返回 0（System），避免 categoryLevels[] 崩溃。
 */
inline int categoryIndex(LogCategory category) {
    const int index = static_cast<int>(category);                 // 枚举底层就是连续整数
    if ((index < 0) || (index >= kLogCategoryCount)) {                // 非法转型或未来新增未同步
        return 0;                                                 // 安全回退到 SYSTEM 槽位
    }
    return index;                                                 // 合法下标，可直接索引数组
}

}  // namespace simlogger
