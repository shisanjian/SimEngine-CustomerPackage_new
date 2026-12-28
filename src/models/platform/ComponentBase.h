#pragma once

/**
 * @file ComponentBase.h
 * @brief 可挂载组件的 C++ 基类（AFSIM 里的 WSF_COMPONENT）。
 *
 * 组件是平台 compound 里的 simple 子模块。父模块是 CombatAircraft / MissilePlatform，
 * 兄弟模块里必有名为 core 的 PlatformCore。
 *
 * 报文不靠 NED connections：sendDirect 打到对方的 in 门。
 * 跨平台：sendToPlatform → 本机 comm → 对端 comm → 目标组件。
 */

#include "platform/CombatMessage.h"
#include "platform/CombatTypes.h"
#include "platform/EngineInjectMessage.h"

#include <omnetpp.h>
#include <string>

namespace models {

class PlatformCore;

class ComponentBase : public omnetpp::cSimpleModule {
public:
    virtual ~ComponentBase(void) {}
    /** @brief NED componentId；空则等于模块实例名（radar/comm/...）。 */
    const std::string &componentId(void) const { return componentId_; }

    /**
     * @brief 本平台的 PlatformCore。
     * @return 父模块下名为 "core" 的子模块；没有则 nullptr
     */
    PlatformCore *hostPlatform(void) const;

    /**
     * @brief 按 NED 子模块名找兄弟（"radar" "comm" "nav" "fireControl" "c2" "seeker"）。
     * @param nedName 子模块实例名，不是 platformId
     */
    omnetpp::cModule *findSibling(const char *nedName) const;

protected:
    /** @brief 两阶段初始化：0 读参，1 才能安全查注册表/指挥链。 */
    virtual int numInitStages(void) const override { return 2; }
    /**
     * @brief OMNeT 分阶段 initialize。
     * @param stage 0=读 componentId；随后调用 initializeComponent(stage)
     */
    virtual void initialize(int stage) override;
    /**
     * @brief 入门消息。CombatMessage / EngineInjectMessage 处理后由本函数 delete。
     * @param msg 定时消息请在派生类里先拦截，不要落到这里被删
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 默认空。派生类可在此打统计。 */
    virtual void finish(void) override;
    /**
     * @brief 派生类读自己 NED 参数、调度定时器。
     * @param stage 与 initialize 相同的 0/1
     */
    virtual void initializeComponent(int stage);

    /**
     * @brief 处理作战报文。默认空。
     * @param msg 基类返回后会 delete；转发必须 msg->dup()
     */
    virtual void onCombatMessage(CombatMessage *msg);

    /**
     * @brief 外部插件 injectData 送到本组件时的解析入口。
     *
     * 基类默认：把报文交给本机 core->applyPluginData（航向、速度、位置等）。
     * 火控、雷达要收自己的键，覆盖本函数，用 msg->field / fieldAsDouble 解析。
     * 基类返回后会 delete msg，转发必须先 dup。
     *
     * @code
     * void FireControl::onInjectData(EngineInjectMessage *msg) {
     *     double n = 0.0;
     *     if (msg->fieldAsDouble("magazine", &n)) {
     *         magazine_ = static_cast<int>(n);
     *     }
     *     ComponentBase::onInjectData(msg);  // 仍把航向等交给 core
     * }
     * @endcode
     */
    virtual void onInjectData(EngineInjectMessage *msg);

    /**
     * @brief 投到本平台另一组件的 in 门（所有权交给对方）。
     * @param componentName 兄弟实例名
     * @param msg 非空；失败会 delete
     */
    void sendLocal(const char *componentName, CombatMessage *msg);

    /**
     * @brief 经本平台 comm 发往其它平台上的指定组件。
     * @param destPlatform 宿平台 platformId；若等于自己则改走 sendLocal
     * @param componentName 对端子模块名，如 "fireControl"
     * @param msg 会填 destPlatform / destComponent
     */
    void sendToPlatform(const std::string &destPlatform, const char *componentName,
                        CombatMessage *msg);

    /**
     * @brief 把源平台 ID 写成 host 的 platformId。
     * @return 同一指针，便于链式调用
     */
    CombatMessage *stampSource(CombatMessage *msg) const;

    std::string componentId_;  ///< 见 componentId()
};

}  // namespace models
