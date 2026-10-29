#pragma once

/**
 * @file EngineClockSchedulers.h
 * @brief 两种时间推进：官方 cSequentialScheduler / cRealTimeScheduler。
 *
 * cSimulation::setScheduler 只能在未搭网时调用，所以用本类做总调度器，
 * 运行中按 ClockMode 转发给两个子调度器。
 */

#include "engine/EngineContext.h"
#include "simapi/ISimulationControl.h"

#include <omnetpp.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace simengine {
namespace adapter {

/** @brief 官方 cRealTimeScheduler 子类：安全墙钟 + 运行中改倍率。 */
class TunableRealTimeScheduler : public omnetpp::cRealTimeScheduler {
public:
    /** @brief 转调 protected startRun（读倍率并锚定墙钟）。 */
    void beginRun() { startRun(); }
    /** @brief OMNeT scaling：1=1:1，2=两倍速，0.5=半速。 */
    void applyOmnetScaling(double scaling);
    void executionResumed() override;
    omnetpp::cEvent *takeNextEvent() override;

protected:
    void startRun() override;

private:
    /** @brief Windows 上用 QPC 商余换算微秒，避免官方 gettime.cc 的 int64 溢出。 */
    static int64_t monotonicUsecs();
    bool waitUntilSafe(int64_t targetTime);
};

/** @brief injectAt / injectData 共用入队项。withPayload=false 只有名字。 */
struct PendingInject {
    std::string modulePath;  ///< 目标路径；compound 则改投 core
    std::string msgName;
    double simTimeSec = 0.0;
    std::map<std::string, std::string> fields;  ///< 字符串键值版 injectData
    std::uint32_t typeId = 0;                   ///< 二进制版的格式编号；字符串版保持 0
    std::vector<std::uint8_t> bytes;            ///< 二进制版已拷贝的结构体字节
    bool withPayload = false;  ///< true=EngineInjectMessage；false=injectAt 的空壳 cMessage
    bool binary = false;       ///< true=typeId + bytes；false=fields
};

struct PendingModuleOp {
    bool isCreate = true;
    std::string parentPath;
    std::string nedType;
    std::string instanceName;
    std::string modulePath;
    std::map<std::string, std::string> params;
};

/**
 * @brief 安装到 cSimulation 的总调度器（内核负责 delete）。
 */
class EngineScheduler : public omnetpp::cScheduler {
public:
    explicit EngineScheduler(EngineContext *ctx);
    ~EngineScheduler() override = default;

    void setSimulation(omnetpp::cSimulation *s) override;
    std::string str() const override;
    void startRun() override;
    void endRun() override;
    void executionResumed() override;
    omnetpp::cEvent *guessNextEvent() override;
    omnetpp::cEvent *takeNextEvent() override;
    void putBackEvent(omnetpp::cEvent *event) override;

    void onClockChanged();
    void queueInject(PendingInject inj);
    void queueModuleOp(PendingModuleOp op);
    void flushPending();
    /** @brief 没有待创建/删除的模块，并且仿真线程没正在执行这一批。 */
    bool moduleOpsIdle();

private:
    omnetpp::cScheduler *active();
    void flushInjects();
    void flushModuleOps();
    bool hasPending();
    ClockMode mode() const;

    EngineContext *ctx_ = nullptr;
    omnetpp::cSequentialScheduler sequential_;
    TunableRealTimeScheduler realtime_;
    std::mutex injectMu_;
    std::vector<PendingInject> injects_;
    std::vector<PendingModuleOp> moduleOps_;
    std::atomic<bool> flushing_;  ///< flushPending 执行期间为真，避免把“正在创建”看成已经完成
};

}  // namespace adapter
}  // namespace simengine
