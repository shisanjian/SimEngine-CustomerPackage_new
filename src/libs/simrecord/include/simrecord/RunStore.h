#pragma once

/**
 * @file RunStore.h
 * @brief 一场运行的简短记录。本版追加到本地文本，数据库实现不连接。
 */

#include "simrecord/Export.h"

#include <cstdint>
#include <string>
#include <vector>

namespace simrecord {

/** @brief 一场录制对应的运行摘要。不含仿真过程里的每一拍。 */
struct RunRecord {
    int64_t wallMs = 0;          ///< 开始录制时的墙钟毫秒
    std::string operatorName;    ///< 操作者登录名，没有则为空
    std::string scenario;        ///< 场景或网络名
    std::string recordFile;      ///< 记录文件路径
    std::string topic;           ///< 这次录制的主题描述，旧文件没有这一列时为空
};

/** @brief 运行记录存储。登录和录制代码只依赖这个接口。 */
class SIMRECORD_API IRunStore {
public:
    virtual ~IRunStore(void) {}
    virtual bool append(const RunRecord &record) = 0;          ///< 追加一场
    virtual std::vector<RunRecord> load(void) const = 0;           ///< 读出全部
    virtual bool isConnected(void) const = 0;                      ///< 文件实现为 true
    virtual std::string lastError(void) const = 0;
};

/** @brief 一行一场的本地文件。首行是 # simrecord-runs 1。 */
class SIMRECORD_API FileRunStore : public IRunStore {
public:
    explicit FileRunStore(const std::string &path);
    virtual ~FileRunStore(void) override;
    virtual bool append(const RunRecord &record) override;
    virtual std::vector<RunRecord> load(void) const override;
    virtual bool isConnected(void) const override;
    virtual std::string lastError(void) const override;

private:
    std::string path_;
    mutable std::string lastError_;
};

/** @brief 数据库运行记录占位。append / load 失败，表示还没连接数据库。 */
class SIMRECORD_API DatabaseRunStore : public IRunStore {
public:
    DatabaseRunStore(void);
    virtual ~DatabaseRunStore(void) override;
    virtual bool append(const RunRecord &record) override;
    virtual std::vector<RunRecord> load(void) const override;
    virtual bool isConnected(void) const override;
    virtual std::string lastError(void) const override;

private:
    std::string lastError_;
};

}  // namespace simrecord
