#pragma once

#include "ComponentBase.h"

#include <string>

namespace models {

/**
 * @brief C2：到点沿指挥链向下属火控发 ENGAGE_ORDER；也可收下级航迹。
 */
class CommandControl : public ComponentBase {
protected:
    /**
     * @brief stage0 读下属/目标/下令时刻；>=0 则调度 orderEvent。
     * @param stage 初始化阶段
     */
    virtual void initializeComponent(int stage) override;

    /**
     * @brief orderEvent 则 issueEngageOrder。
     * @param msg 定时或作战报文
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;

    /**
     * @brief 统计航迹；空 orderTarget 时可用航迹目标补上。LAUNCH_ACK 打日志。
     * @param msg 基类随后 delete
     */
    virtual void onCombatMessage(CombatMessage *msg) override;

    /** @brief 打印收到航迹数与已发命令数。 */
    virtual void finish(void) override;

    virtual ~CommandControl(void);

    /**
     * @brief 向 orderSubordinate（或注册表里第一个下属）sendToPlatform ENGAGE。
     * 无下属或无目标则打印后返回。
     */
    void issueEngageOrder(void);

private:
    std::string orderSubordinate_;             ///< 命令接收方 platformId
    std::string orderTarget_;                  ///< 攻击目标 platformId
    omnetpp::simtime_t issueOrderTime_;        ///< <0 不主动下令
    omnetpp::cMessage *orderEvent_ = nullptr;  ///< 下令闹钟
    int tracksHeard_ = 0;                      ///< 收到航迹条数
    int ordersIssued_ = 0;                     ///< 成功发出的交战命令数
};

}  // namespace models
