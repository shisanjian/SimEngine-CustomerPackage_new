#pragma once

#include "platform/ComponentBase.h"

#include <chrono>

namespace models {

/**
 * @brief 导弹导引头：周期锁定 host->targetId()，向 nav 发 GUIDANCE。
 *
 * 目标死亡或超出 seekerRangeKm 则本拍不更新航向（继续沿上一航向飞）。
 *
 * 【教程：可丢拍】周期自闹钟 seekEvent 允许追赶；下令/发射/命中不要用这套。
 * Wall 下若墙上已落后超过 catchUpBehindTicks 拍，预约时跳过中间拍。
 */
class Seeker : public ComponentBase {
protected:
    /**
     * @brief stage0 读作用距离/周期并调度 seekEvent。
     * @param stage 初始化阶段
     */
    virtual void initializeComponent(int stage) override;
    /**
     * @brief seekEvent 则 updateGuidance，再按可丢拍规则预约下一拍。
     * @param msg 定时或其它
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 打印锁定次数与丢拍次数。 */
    virtual void finish(void) override;
    virtual ~Seeker(void);

    /** @brief 算 headingDegTo，sendLocal("nav", GUIDANCE)。 */
    void updateGuidance(void);

    /**
     * @brief 教程：算下一拍延迟。落后则返回 N 个周期，中间拍不进队列。
     */
    omnetpp::simtime_t nextSeekDelay(void);

private:
    double seekerRangeKm_ = 40.0;              ///< 作用距离（公里）
    omnetpp::simtime_t seekInterval_;          ///< 更新周期
    omnetpp::cMessage *seekEvent_ = nullptr;
    int lockCount_ = 0;                        ///< 成功给出制导的次数
    bool hadLock_ = false;                     ///< 曾经锁过，用于打“丢失目标”
    bool catchUpSkip_ = false;                ///< 是否启用可丢拍
    double catchUpBehindTicks_ = 2.0;         ///< 墙钟落后达到几拍才跳
    int skipCount_ = 0;                       ///< 本场跳过的寻的拍数
    bool seekWallArmed_ = false;              ///< 是否已有上一拍墙钟
    std::chrono::steady_clock::time_point lastSeekWall_{};
};

}  // namespace models
