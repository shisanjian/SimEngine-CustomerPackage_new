#pragma once

#include "platform/ComponentBase.h"

#include "weapons/DynamicSpawner.h"

#include <string>

namespace models {

/**
 * @brief 火控：收航迹/交战命令，在仿真中途 create 导弹平台。
 *
 * 不在 NED 里预先摆导弹。tryLaunch 组 MissileLaunchSpec 后调 core->launchMissile。
 */
class FireControl : public ComponentBase {
protected:
    /**
     * @brief stage0 读弹舱/导弹参数，若 autoLaunchTime>=0 则预约自动发射。
     * @param stage 初始化阶段
     */
    virtual void initializeComponent(int stage) override;
    /**
     * @brief 处理 autoLaunchEvent / orderLaunchEvent，到点 tryLaunch。
     * @param msg 定时或作战报文
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /**
     * @brief TRACK_REPORT 可补 assignedTarget；ENGAGE_ORDER 后延迟 launchDelay 再射。
     * @param msg 基类随后 delete
     */
    virtual void onCombatMessage(CombatMessage *msg) override;
    /** @brief 打印已发射数与余弹。 */
    virtual void finish(void) override;
    virtual ~FireControl(void);

    /** @brief 校验弹舱与目标存活后 spawn 导弹，成功则 magazine-1 并通知本机 c2。 */
    void tryLaunch(void);

private:
    int magazine_ = 0;                         ///< 余弹
    int launched_ = 0;                         ///< 已成功发射数（用于 ID 序号）
    std::string assignedTarget_;               ///< 当前交战目标 platformId
    std::string missileNedType_;               ///< 默认 simengine.platform.MissilePlatform
    std::string missileIdPrefix_;              ///< 如 MSL-STK-
    double missileSpeedMps_ = 800.0;
    double missileKillRadiusKm_ = 0.15;
    double missileMaxFlightSec_ = 60.0;
    omnetpp::simtime_t autoLaunchTime_;        ///< <0 关闭自动发射
    omnetpp::simtime_t launchDelay_;           ///< 收到命令后再等这么久
    omnetpp::cMessage *autoLaunchEvent_ = nullptr;
    omnetpp::cMessage *orderLaunchEvent_ = nullptr;
};

}  // namespace models
