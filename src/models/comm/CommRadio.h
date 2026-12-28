#pragma once

#include "platform/ComponentBase.h"

namespace models {

/**
 * @brief 电台：按距离在平台间转发 CombatMessage（AFSIM 的 WSF_COMM）。
 *
 * 入站：destPlatform 空或等于本机 → deliverLocal；否则 forwardRemote。
 * 超 rangeKm 丢弃。转发必须 dup，因为基类会 delete 原报文。
 */
class CommRadio : public ComponentBase {
public:
    virtual ~CommRadio(void) {}
protected:
    /**
     * @brief stage0 读 rangeKm；stage1 打印半径。
     * @param stage 初始化阶段
     */
    virtual void initializeComponent(int stage) override;
    /** @brief 直接交给基类（识别 CombatMessage）。 */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /**
     * @brief 按宿平台分流本地投递 / 远程转发。
     * @param msg 原报文，不要在此 delete
     */
    virtual void onCombatMessage(CombatMessage *msg) override;
    /**
     * @brief sendDirect 到本平台 destComponent；名为空则按 kind 猜 fireControl/c2。
     * @param msg 会 dup 后再发
     */
    void deliverLocal(CombatMessage *msg);

    /**
     * @brief 查注册表、算距离，送到对端 comm.in。
     * @param msg 会 dup
     */
    void forwardRemote(CombatMessage *msg);

private:
    double rangeKm_ = 200.0;  ///< NED rangeKm，公里
};

}  // namespace models
