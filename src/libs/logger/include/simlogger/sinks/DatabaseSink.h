#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file DatabaseSink.h
 * @brief 日志数据库索引接口。文件保存全文，数据库只存检索字段；达梦接入预留。
 *
 * 查询流程：查询条件 → 索引检索 → 定位日志文件 (file_path + offset) → 读取详细内容。
 * 当前 indexEnabled=false，本接口不会被挂到写路径上；MemoryDatabaseSink 供联调，
 * DamengDatabaseSink 是占位，connect() 固定返回 false，不链接达梦客户端。
 */

#include "simlogger/Export.h"        // 跨 DLL 导出
#include "simlogger/LogLevel.h"      // LogQuery::minLevel
#include "simlogger/LogRecord.h"     // makeIndex 的输入
#include "simlogger/sinks/ILogSink.h"  // 继承 ILogSink，可被写线程当普通 sink 调用

#include <cstddef>  // std::size_t：查询条数上限
#include <cstdint>  // uint64_t：编号、时间戳、文件偏移
#include <string>   // 路径、模块名、校验和
#include <vector>   // query() 返回多行索引

namespace simlogger {

/** @brief 写入数据库的索引行（对应后续 log 表）。不含消息全文，全文在文件里。 */
struct LogIndexRecord {
    uint64_t logId = 0;          // 与 LogRecord.id 对应，便于对齐
    uint64_t timestamp = 0;      // 墙钟毫秒，范围查询用
    double simTime = 0.0;        // 仿真秒，范围查询用
    std::string module;          // 模块名，支持子串匹配
    std::string level;           // 等级文本 TRACE/DEBUG/...
    std::string category;        // 类别文本 SYSTEM/EVENT/...
    std::string filePath;        // 相对或绝对路径，如 config/logs/2026-09-16/runtime.log
    uint64_t offset = 0;         // 该行在文件中的起始字节，readDetail 用 seekg 定位
    std::string checksum;        // 消息 FNV-1a 十六进制，用于完整性核对
};

/** @brief 索引查询条件；空字符串 / 0 / 负时间表示该字段不限制。 */
struct LogQuery {
    uint64_t fromTimestamp = 0;          // 墙钟下限（含）；0 表示不限
    uint64_t toTimestamp = 0;            // 墙钟上限（含）；0 表示不限
    double fromSimTime = -1.0;           // 仿真时间下限；负值表示不限
    double toSimTime = -1.0;             // 仿真时间上限；负值表示不限
    std::string module;                  // 模块名子串；空表示不限
    std::string category;                // 类别精确匹配；空表示不限
    LogLevel minLevel = LogLevel::Trace; // 最低等级（含）；默认 Trace 即不过滤等级
    std::size_t limit = 1000;            // 最多返回条数，防止一次扫出过多
};

/**
 * @brief 数据库索引 Sink。当前提供内存实现；DamengDatabaseSink 为达梦占位。
 * write() 会把 LogRecord 转成 LogIndexRecord 再 writeIndex。
 */
class SIMLOGGER_API DatabaseSink : public ILogSink {
public:
    virtual ~DatabaseSink() {}  // 虚析构，允许通过基类指针释放

    virtual bool writeIndex(const LogIndexRecord &index) = 0;                          // 写入一行索引
    virtual std::vector<LogIndexRecord> query(const LogQuery &query) const = 0;        // 按条件检索
    virtual bool readDetail(const LogIndexRecord &index, std::string *outLine) const = 0;  // 按路径+偏移回读文件一行
    virtual bool isConnected() const = 0;                                              // 内存实现恒 true；达梦占位恒 false

    void write(const LogRecord &record, const std::string &formatted) override;  // ILogSink：转索引后写入
    void flush() override {}                                                     // 内存实现无需刷盘
    const char *name() const override { return "database"; }                     // 后端标识

    /** @brief 最近一次文件写入位置，由 FileSink 在写盘后回填，索引才能指向正确字节。 */
    void setLastFileLocation(const std::string &filePath, uint64_t offset);
    std::string lastFilePath() const { return lastFilePath_; }   // 供外部读取最近路径
    uint64_t lastFileOffset() const { return lastFileOffset_; }  // 供外部读取最近偏移

protected:
    LogIndexRecord makeIndex(const LogRecord &record, const std::string &formatted) const;  // 字段拷贝 + FNV 校验和

    std::string lastFilePath_;       // FileSink 回填的当前 runtime.log 路径
    uint64_t lastFileOffset_ = 0;    // 写入本行之前的文件大小，即本行起始偏移
};

/** @brief 进程内索引，便于当前联调；后续可替换为达梦。数据只在本进程内存，不落库。 */
class SIMLOGGER_API MemoryDatabaseSink : public DatabaseSink {
public:
    MemoryDatabaseSink();   // 分配 Impl（互斥锁 + vector）
    ~MemoryDatabaseSink();  // 释放 Impl

    bool writeIndex(const LogIndexRecord &index) override;                     // 追加到内存 vector
    std::vector<LogIndexRecord> query(const LogQuery &query) const override;   // 线性扫描过滤
    bool readDetail(const LogIndexRecord &index, std::string *outLine) const override;  // ifstream + seekg
    bool isConnected() const override { return true; }                         // 内存实现始终“已连接”

private:
    MemoryDatabaseSink(const MemoryDatabaseSink &);             // 禁止拷贝：Impl 指针不能共享
    MemoryDatabaseSink &operator=(const MemoryDatabaseSink &);  // 禁止赋值

    class Impl;   // 锁和行数据藏在 cpp
    Impl *impl_;  // 堆上实现体
};

/**
 * @brief 达梦数据库占位实现。connect() 目前返回 false，不引入达梦客户端依赖。
 * 所有写/查都失败，避免误以为已经接到真实库。
 */
class SIMLOGGER_API DamengDatabaseSink : public DatabaseSink {
public:
    DamengDatabaseSink();   // connected_=false
    ~DamengDatabaseSink();  // 空析构，占位无需释放连接

    /** @brief 后续接入：host / user / password / schema。当前忽略参数并返回 false。 */
    bool connect(const std::string &host, int port,
                 const std::string &user, const std::string &password,
                 const std::string &schema);

    bool writeIndex(const LogIndexRecord &index) override;                     // 占位：直接失败
    std::vector<LogIndexRecord> query(const LogQuery &query) const override;   // 占位：返回空
    bool readDetail(const LogIndexRecord &index, std::string *outLine) const override;  // 占位：失败
    bool isConnected() const override;                                         // 返回 connected_（当前恒 false）

private:
    DamengDatabaseSink(const DamengDatabaseSink &);             // 禁止拷贝
    DamengDatabaseSink &operator=(const DamengDatabaseSink &);  // 禁止赋值

    bool connected_;          // 是否已连上达梦；占位实现永远是 false
    std::string lastError_;   // 最近一次失败原因，便于以后真正接入时排查
};

/**
 * @brief 日志索引的预留接口名。本版实现是 MemoryDatabaseSink，以后可换成 DamengDatabaseSink。
 * 业务只依赖 writeIndex / query / readDetail，不写 SQL。
 */
typedef DatabaseSink ILogIndex;

}  // namespace simlogger
