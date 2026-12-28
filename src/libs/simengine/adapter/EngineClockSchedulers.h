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
#include <set>
#include <string>
#include <vector>

namespace simengine {
namespace adapter {

/** @brief 官方 cRealTimeScheduler 子类：安全墙钟 + 运行中改倍率。 */
class TunableRealTimeScheduler : public omnetpp::cRealTimeScheduler {
public:
    virtual ~TunableRealTimeScheduler(void) {}
    /** @brief 转调 protected startRun（读倍率并锚定墙钟）。 */
    void beginRun(void) { startRun(); }
    /** @brief OMNeT scaling：1=1:1，2=两倍速，0.5=半速。 */
    void applyOmnetScaling(double scaling);
    virtual void executionResumed(void) override;
    virtual omnetpp::cEvent *takeNextEvent(void) override;

protected:
    virtual void startRun(void) override;

private:
    /** @brief Windows 上用 QPC 商余换算微秒，避免官方 gettime.cc 的 int64 溢出。 */
    static int64_t monotonicUsecs(void);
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
    virtual ~EngineScheduler(void) override = default;

    virtual void setSimulation(omnetpp::cSimulation *s) override;
    virtual std::string str(void) const override;
    virtual void startRun(void) override;
    virtual void endRun(void) override;
    virtual void executionResumed(void) override;
    virtual omnetpp::cEvent *guessNextEvent(void) override;
    virtual omnetpp::cEvent *takeNextEvent(void) override;
    virtual void putBackEvent(omnetpp::cEvent *event) override;

    void onClockChanged(void);
    void queueInject(PendingInject inj);
    void queueModuleOp(PendingModuleOp op);
    void flushPending(void);
    /** @brief 没有待创建/删除的模块，并且仿真线程没正在执行这一批。 */
    bool moduleOpsIdle(void);

private:
    omnetpp::cScheduler *active(void);
    void flushInjects(void);
    void flushModuleOps(void);
    void noteDroppedInject(const PendingInject &inj);
    bool hasPending(void);
    ClockMode mode(void) const;

    EngineContext *ctx_ = nullptr;
    omnetpp::cSequentialScheduler sequential_;
    TunableRealTimeScheduler realtime_;
    std::mutex injectMu_;
    std::vector<PendingInject> injects_;
    std::vector<PendingModuleOp> moduleOps_;
    std::atomic<bool> flushing_;  ///< flushPending 执行期间为真，避免把“正在创建”看成已经完成
    int droppedInjects_ = 0;              ///< 找不到目标模块而被丢掉的注入条数
    int droppedPathsOverflow_ = 0;        ///< 超过详报上限后只计数的路径数
    std::set<std::string> droppedPaths_;  ///< 已经详报过的错误路径
};

}  // namespace adapter
}  // namespace simengine
