/**
 * @file DatabaseSink.cpp
 * @brief 内存索引实现 + 达梦占位。查询走索引，详情再按 file_path/offset 回读文件。
 *
 * 当前 LoggerConfig::indexEnabled 默认 false，本文件不会挂到写路径上。
 * MemoryDatabaseSink 方便以后打开索引做联调；DamengDatabaseSink 所有操作失败，不链发达梦 SDK。
 */

#include "simlogger/sinks/DatabaseSink.h"  // 三个类的声明
#include "LogFormatter.h"                  // checksumFnv1a

#include <fstream>  // readDetail：按偏移读一行
#include <mutex>    // 保护内存行表
#include <vector>   // 索引行存储

namespace simlogger {

/** ILogSink 入口：把结构化记录转成索引行。formatted 目前不入库（全文在文件里）。 */
void DatabaseSink::write(const LogRecord &record, const std::string &formatted) {
    (void)formatted;  // 保留参数以匹配接口，避免未使用告警
    writeIndex(makeIndex(record, formatted));
}

/** FileSink 写完后回填，使本条索引指向 runtime.log 中即将写入/刚准备写入的位置。 */
void DatabaseSink::setLastFileLocation(const std::string &filePath, uint64_t offset) {
    lastFilePath_ = filePath;
    lastFileOffset_ = offset;
}

/** 从 LogRecord 抽出检索字段；checksum 只对 message 计算，便于核对正文是否被改。 */
LogIndexRecord DatabaseSink::makeIndex(const LogRecord &record, const std::string &formatted) const {
    (void)formatted;  // 预留：以后可对整行做校验
    LogIndexRecord index;
    index.logId = record.id;
    index.timestamp = record.timestamp;
    index.simTime = record.simTime;
    index.module = record.module;
    index.level = toString(record.level);
    index.category = record.category;
    index.filePath = lastFilePath_;
    index.offset = lastFileOffset_;
    index.checksum = checksumFnv1a(record.message);
    return index;
}

/** 内存表：一把互斥锁 + 全部索引行。进程退出即丢失，仅供当前阶段联调。 */
class MemoryDatabaseSink::Impl {
public:
    mutable std::mutex mu;                 // query 是 const，所以 mu 必须 mutable
    std::vector<LogIndexRecord> rows;      // 追加型，不做删除
};

MemoryDatabaseSink::MemoryDatabaseSink() : impl_(new Impl()) {}

MemoryDatabaseSink::~MemoryDatabaseSink() {
    delete impl_;
    impl_ = 0;
}

bool MemoryDatabaseSink::writeIndex(const LogIndexRecord &index) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->rows.push_back(index);  // 追加；返回 true 表示“已接受”
    return true;
}

/** 线性扫描。条件为“关闭”时跳过该过滤项。module 用子串匹配，category 精确匹配。 */
std::vector<LogIndexRecord> MemoryDatabaseSink::query(const LogQuery &query) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<LogIndexRecord> out;
    for (std::size_t i = 0; i < impl_->rows.size(); ++i) {
        const LogIndexRecord &row = impl_->rows[i];
        if (query.fromTimestamp > 0 && row.timestamp < query.fromTimestamp) {
            continue;  // 墙钟过早
        }
        if (query.toTimestamp > 0 && row.timestamp > query.toTimestamp) {
            continue;  // 墙钟过晚
        }
        if (query.fromSimTime >= 0.0 && row.simTime < query.fromSimTime) {
            continue;  // 仿真时间过早；负值表示不限制
        }
        if (query.toSimTime >= 0.0 && row.simTime > query.toSimTime) {
            continue;  // 仿真时间过晚
        }
        if (!query.module.empty() && row.module.find(query.module) == std::string::npos) {
            continue;  // 模块名不包含关键字
        }
        if (!query.category.empty() && row.category != query.category) {
            continue;  // 类别必须完全一致
        }
        if (logLevelFromString(row.level) < query.minLevel) {
            continue;  // 低于最低等级
        }
        out.push_back(row);
        if (query.limit > 0 && out.size() >= query.limit) {
            break;  // 达到条数上限
        }
    }
    return out;
}

/** 打开 filePath，seek 到 offset，读一行到 *outLine。失败返回 false，不抛异常。 */
bool MemoryDatabaseSink::readDetail(const LogIndexRecord &index, std::string *outLine) const {
    if (!outLine) {                 // 调用约定：必须提供输出缓冲
        return false;
    }
    if (index.filePath.empty()) {   // 没有文件路径无法回读
        return false;
    }
    std::ifstream in(index.filePath.c_str());
    if (!in) {                      // 文件不存在或打不开
        return false;
    }
    if (index.offset > 0) {
        in.seekg(static_cast<std::streamoff>(index.offset));  // 定位到该行起始字节
    }
    if (!std::getline(in, *outLine)) {  // 读失败或已到文件末尾
        return false;
    }
    return true;
}

DamengDatabaseSink::DamengDatabaseSink() : connected_(false) {}  // 占位：从未连接

DamengDatabaseSink::~DamengDatabaseSink() {}  // 没有真实连接可关

/** 后续接入达梦时在此打开会话。现在忽略全部参数，写下错误说明并返回 false。 */
bool DamengDatabaseSink::connect(const std::string &host, int port,
                                 const std::string &user, const std::string &password,
                                 const std::string &schema) {
    (void)host;       // 预留：服务器地址
    (void)port;       // 预留：端口
    (void)user;       // 预留：用户
    (void)password;   // 预留：口令（真正接入时不要写进日志）
    (void)schema;     // 预留：模式/表空间
    connected_ = false;
    lastError_ = "DamengDatabaseSink is a stub; DaMeng client is not linked yet";
    return false;
}

bool DamengDatabaseSink::writeIndex(const LogIndexRecord &index) {
    (void)index;      // 未连接，丢弃
    return false;
}

std::vector<LogIndexRecord> DamengDatabaseSink::query(const LogQuery &query) const {
    (void)query;
    return std::vector<LogIndexRecord>();  // 空结果，避免调用方误以为查到了数据
}

bool DamengDatabaseSink::readDetail(const LogIndexRecord &index, std::string *outLine) const {
    (void)index;
    (void)outLine;
    return false;
}

bool DamengDatabaseSink::isConnected() const {
    return connected_;  // 占位实现恒为 false
}

}  // namespace simlogger
