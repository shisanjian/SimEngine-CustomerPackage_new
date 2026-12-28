#pragma once

#include "platform/ComponentBase.h"

namespace models {

/**
 * @brief 机载雷达：周期扫注册表，向本机火控和上级 C2 发航迹。
 *
 * 与 RadarScenario 里独立的 Radar 模块不是同一个类。
 */
class RadarSensor : public ComponentBase {
protected:
    /**
     * @brief stage0 读半径/周期并调度 scanEvent；stage1 打印就绪。
     * @param stage 初始化阶段
     */
    virtual void initializeComponent(int stage) override;
    /**
     * @brief scanEvent 则 performScan 并再预约；其它走基类。
     * @param msg 定时或作战报文
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 打印扫描次数与累计探测数。 */
    virtual void finish(void) override;
    virtual ~RadarSensor(void);

    /** @brief 遍历注册表，敌方进半径则 sendLocal 火控，有上级再 sendToPlatform C2。 */
    void performScan(void);

private:
    double rangeKm_ = 80.0;                    ///< 探测半径（公里）
    bool detectFriendly_ = false;              ///< true 时同阵营也报
    omnetpp::simtime_t scanInterval_;          ///< 扫描周期
    omnetpp::cMessage *scanEvent_ = nullptr;   ///< 扫描闹钟
    int scanCount_ = 0;                        ///< 已扫描次数
    int detectCount_ = 0;                      ///< 半径内命中累计
};

}  // namespace models
