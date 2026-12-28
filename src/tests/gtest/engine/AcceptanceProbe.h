#pragma once

/**
 * @file AcceptanceProbe.h
 * @brief 验收用的仿真探针。只编进测试 exe，不进产品库。
 *
 * 不同网络通过 NED 参数 mode 选择场景：查询、排序、一次性、周期、异常、
 * 固定步长、墙钟倍率、吞吐和同一时刻的一批事件。
 */

#include <chrono>
#include <mutex>
#include <string>
#include <vector>

#include <omnetpp.h>

namespace models {

/** @brief 仿真线程写入，测试线程在暂停或结束后读取。 */
struct AcceptanceTrace {
    std::mutex mu;
    std::string modulePath;           ///< 探针全路径，给 cancelEvents / injectAt 用
    std::vector<std::string> names;   ///< 已执行事件的名字，按实际执行顺序
    std::vector<double> times;        ///< 与 names 对齐的仿真秒
    int boomCount = 0;                ///< 故意抛出的次数
    int pumpCount = 0;                ///< 吞吐场景已执行的事件数
    long long singleMaxUs = 0;        ///< 单次 handleMessage 的最长墙钟微秒
    long long batchUs = 0;            ///< 同一仿真时刻整批事件的墙钟微秒
    bool finished = false;
};

extern AcceptanceTrace g_acceptance;

/**
 * @brief 简单模块。C++ 类在 models 命名空间，与 NED 的 @namespace 一致。
 */
class AcceptanceProbe : public omnetpp::cSimpleModule {
public:
    virtual ~AcceptanceProbe(void) {}
protected:
    std::string mode_;                 ///< NED 里的场景名，例如 query、order、fault
    double durationSec_ = 0.2;         ///< 倍率场景跑到这个仿真秒就不再续排
    bool switchScale_ = false;         ///< 为真时第一拍后暂停，让测试改倍率
    int beats_ = 0;                    ///< 周期场景已经执行的拍数
    int cycleLeft_ = 0;                ///< 同一时刻还剩几条 cycle 没处理
    bool scalePaused_ = false;         ///< 倍率场景是否已经请求过一次暂停
    omnetpp::cMessage *periodic_ = nullptr;  ///< 下一条还没到的周期消息，结束时要取消
    std::chrono::steady_clock::time_point batchStart_{};  ///< 同一批事件第一件的墙钟起点
    bool batchStarted_ = false;        ///< 这一批是否已经记下起点

    virtual void initialize(void) override;
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    virtual void finish(void) override;

    /** @brief 记下名字和当前仿真秒。 */
    void record(const std::string &name, double simTimeSec);
    void noteHandleTime(long long micros);
};

}  // namespace models
