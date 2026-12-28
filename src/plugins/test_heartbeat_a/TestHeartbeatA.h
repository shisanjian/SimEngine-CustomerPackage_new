#pragma once

/**
 * @file TestHeartbeatA.h
 * @brief 状态监控自测插件 A（id = "test.heartbeat.a"）—— **恒在线样板**。
 *
 * 用途：给 `monitor.status` 的健康表提供一个“永远正常”的对照行，
 *       用来验证“接入正确 = 一直 online=1、reason=Online”。
 *
 * 与监控的协作方式（即文档 §一 的“四步接入”，本插件就是那份示例的实体版）：
 *   ① 成员  simapi::PluginHeartbeatSender hb_
 *   ② onLoad   hb_.bind(ctx, id())          —— 绑定总线与自己的 id
 *   ③ onInit   hb_.attachToTick(*ctx_)      —— 挂到监控统一节拍（此后零定时器/零线程）
 *   ④ onStart  hb_.setState(Running)        —— 界定运行阶段
 *      onStop   hb_.beat(Stopped)           —— 补终态帧，监控立即判 NormalStop
 *      onUnload hb_.detachFromTick()        —— 必须退订，否则回调打到已销毁对象
 *
 * 入册方式：**无需自注册**。宿主把 DLL 装进 `config/plugins.json` 并装载成功后，
 *           监控通过框架 API `IPluginContext::listLoadedPluginIds()` 自动发现本插件。
 */

#include "simapi/monitor_api.h"
#include "simfw/IPlugin.h"
#include "simfw/IPluginContext.h"
#include "simfw/Types.h"

namespace testhb {

/**
 * @brief 恒在线心跳插件：挂监控节拍，每拍自动上报 Running。
 */
class TestHeartbeatA : public simfw::IPlugin {
public:
    /** @brief 构造：初始为 Discovered。 */
    TestHeartbeatA(void);
    /** @brief 虚析构。 */
    virtual ~TestHeartbeatA(void) override;

    /** @brief 插件唯一 id（须与 config/plugins.json 登记一致）。 */
    virtual const char *id(void) const override { return "test.heartbeat.a"; }
    /** @brief 当前插件生命周期状态。 */
    virtual simfw::PluginState state(void) const override { return state_; }

    // ---- IPlugin 生命周期 ----
    /** @brief 装载：保存上下文并 hb_.bind()。 */
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    /** @brief 初始化：attachToTick()，此后每拍自动上报。 */
    virtual simfw::Result onInit(void) override;
    /** @brief 启动：切到 Running 并打印已装载插件全集。 */
    virtual simfw::Result onStart(void) override;
    /** @brief 停止：补发终态帧 Stopped（监控立即判 NormalStop）。 */
    virtual simfw::Result onStop(void) override;
    /** @brief 卸载：退订节拍并清空上下文。 */
    virtual simfw::Result onUnload(void) override;

private:
    simfw::IPluginContext *ctx_ = nullptr;                        ///< 宿主上下文
    simfw::PluginState state_ = simfw::PluginState::Discovered;    ///< 生命周期状态
    simapi::PluginHeartbeatSender hb_;                            ///< 四步接入用的心跳发送器
};

}  // namespace testhb
