#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file LogConfig.h
 * @brief SimLogger 初始化配置。宿主启动时设置一次，插件不得再创建独立 logger。
 *
 * SimHost 从 config/logger.json 覆盖使用人员能改的几项；文件缺失时仍用这些缺省。
 * 插件再次调用 initialize() 只会更新等级，不会新建第二套写线程/文件。
 */

#include "simlogger/LogLevel.h"  // LogLevel / LogCategory / kLogCategoryCount

#include <cstddef>  // std::size_t：文件大小、队列容量
#include <string>   // 日志根目录路径

namespace simlogger {

/** @brief 异步队列满时的策略。仿真线程不能长时间阻塞，因此即使 Block 也带超时。 */
enum class LogOverflowPolicy {
    DropLowest = 0,  // 默认：丢弃低于 WARN 的新记录；ERROR/FATAL（mustKeep）尽量挤掉旧记录后入队
    DropOldest = 1,  // 丢掉队列最旧的一条，给新记录腾位
    Block = 2        // 短暂等待空位（mustKeep 等 100ms，普通等 5ms），超时仍可能丢
};

/** @brief 日志系统配置，全部字段都有安全缺省值，宿主只需改关心的几项。 */
struct LoggerConfig {
    std::string logDirectory = "config/logs";           // 日志根目录；其下按 YYYY-MM-DD 分子目录
    std::size_t maxFileSizeBytes = 10 * 1024 * 1024;    // 单文件滚动阈值，默认 10MB
    std::size_t maxFilesPerDay = 8;                     // 同一天同一通道（runtime/error/security）最多保留的滚动文件数
    int archiveDays = 30;                               // 超过该天数的日期目录移入 archive/
    int purgeArchiveDays = 90;                          // archive 里超过该天数的日期目录删除；<=0 表示不删除
    std::size_t queueCapacity = 8192;                   // 异步队列容量；满了按 overflowPolicy 处理
    bool consoleEnabled = true;                         // 是否同时打到控制台（spdlog color sink）
    bool fileEnabled = true;                            // 是否写滚动文件（当前主输出）
    bool asyncEnabled = true;                           // true：仿真线程只入队；false：调用线程同步写盘
    bool indexEnabled = false;                          // 数据库索引后续再接达梦；当前只写日志文件
    bool logPerfStats = false;                          // 一场仿真结束时是否把性能统计写进日志
    LogLevel globalLevel = LogLevel::Info;              // 未单独配置的类别使用该阈值
    LogLevel categoryLevels[kLogCategoryCount];         // 按类别覆盖；Off 在此处表示“未设置，继承 globalLevel”
    LogOverflowPolicy overflowPolicy = LogOverflowPolicy::DropLowest;  // 队列满时的默认策略

    LoggerConfig(void) {
        for (int i = 0; i < kLogCategoryCount; ++i) {   // 先全部标成“未设置”
            categoryLevels[i] = LogLevel::Off;          // Off 在此处表示继承全局，不是把该类别关掉
        }
        // 缺省策略（logger.json 没写到的类别仍用这里）：安全审计不能太松，模型要看 Debug，事件通道默认只打警告
        categoryLevels[categoryIndex(LogCategory::Security)] = LogLevel::Info;
        categoryLevels[categoryIndex(LogCategory::Model)] = LogLevel::Debug;
        categoryLevels[categoryIndex(LogCategory::Event)] = LogLevel::Warn;
    }
};

}  // namespace simlogger
