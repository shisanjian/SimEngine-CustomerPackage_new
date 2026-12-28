#pragma once  // 防止头文件重复包含

/**
 * @file PriorityProbe.h
 * @brief 【优先级测试】同一仿真时刻多条 cMessage，验证 FES 按优先级弹出。
 *
 * 两段预约（都在 initialize 里一次性 scheduleAt）：
 *   t+1ps：故意按 low → high → mid 的入队顺序，期望弹出 high → mid → low
 *   t+2ps：三条同为 Normal，期望 FIFO：fifoA → fifoB → fifoC
 *
 * 控制块 g_priorityProbe 给 main 读处理顺序。C++ 命名空间 models。
 */

#include <omnetpp.h>
#include <string>
#include <vector>

namespace models {

/** @brief 宿主与模块之间的结果块（同一进程全局）。 */
struct PriorityProbeControl {
    std::vector<std::string> order;  ///< handleMessage 见到的消息名，按实际处理顺序
    bool finished;                   ///< finish() 已跑过

    PriorityProbeControl(void) : finished(false) {}
};

extern PriorityProbeControl g_priorityProbe;

/**
 * @brief 探针模块：initialize 投下 6 条消息，handleMessage 只记录名字。
 */
class PriorityProbe : public omnetpp::cSimpleModule {
public:
    virtual ~PriorityProbe(void) {}
protected:
    virtual void initialize(void) override;
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    virtual void finish(void) override;

    /** @brief 设优先级后预约到指定仿真时刻（消息尚未入 FES 时才能改优先级）。 */
    void scheduleNamed(omnetpp::simtime_t when, const char *name, int priority);
};

}  // namespace models
