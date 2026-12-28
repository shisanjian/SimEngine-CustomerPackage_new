#pragma once

/**
 * @file TestHeartbeatB.h
 * @brief 状态监控自测插件 B（id = "test.heartbeat.b"）—— **周期断联演示**。
 *
 * 与 A 的差异（就是本套自测要对比的核心）：
 *   - A 依赖监控统一下发的节拍（零线程、零定时器）；
 *   - B **不挂节拍**，改用自有后台线程每秒自主 `beat()` —— 模拟“真实业务插件自己跑循环，
 *     循环卡住 / 线程停摆时不再上报心跳”的场景。
 *
 * 断联节奏（默认参数见 .cpp 顶部常量）：
 *   每 10s 一个周期 —— 前 5s 正常上报，后 5s 完全静默；
 *   监控侧默认阈值 3s 超时 + 2 拍防抖 ⇒ 静默约 2s 后该行翻成 `online=0 reason=HeartbeatTimeout`，
 *   恢复上报后的下一拍再翻回 `online=1 reason=Online`。
 *
 * 实现约定（框架推荐：用进程线程池，不要自己 `new std::thread`，见 IPluginContext.h:28）：
 *   `onStart` 用 `ctx_->threadPool().submit(...)` 跑 `heartbeatLoop()`；
 *   `onStop` / `onUnload` 先置 `stop_` 再 `future.wait()`，确保线程退出后才做其它清理。
 *
 * ⚠️ 刻意**不**调用 `hb_.attachToTick()`：接入文档 §一 要求“同一插件每拍只报一条”，
 *    既挂节拍又自行 beat 会变成双份上报。
 * ⚠️ 模拟断联用“**不发帧**”实现；**不要**改用 `beat(Stopped/Faulted)` —— 那是终态帧，
 *    一旦发出该发送器永久静默（`terminated_` 锁存），没法再演示恢复。
 */

#include "simapi/monitor_api.h"
#include "simfw/IPlugin.h"
#include "simfw/IPluginContext.h"
#include "simfw/Types.h"

#include <atomic>
#include <future>

namespace testhb {

/**
 * @brief 周期断联插件：自有线程自主心跳，按固定节奏制造“离线→恢复”。
 */
class TestHeartbeatB : public simfw::IPlugin {
public:
    /** @brief 构造：初始为 Discovered，停止标志置位。 */
    TestHeartbeatB(void);
    /** @brief 虚析构（兜底停线程）。 */
    virtual ~TestHeartbeatB(void) override;

    /** @brief 插件唯一 id（须与 config/plugins.json 登记一致）。 */
    virtual const char *id(void) const override { return "test.heartbeat.b"; }
    /** @brief 当前插件生命周期状态。 */
    virtual simfw::PluginState state(void) const override { return state_; }

    // ---- IPlugin 生命周期 ----
    /** @brief 装载：保存上下文并 hb_.bind()。 */
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    /** @brief 初始化：不发首帧（首帧在 onStart，避免宽限期内被误判）。 */
    virtual simfw::Result onInit(void) override;
    /** @brief 启动：发首帧 + 提交心跳循环任务。 */
    virtual simfw::Result onStart(void) override;
    /** @brief 停止：先停心跳线程，再补发终态帧。 */
    virtual simfw::Result onStop(void) override;
    /** @brief 卸载：兜底停线程并清空上下文。 */
    virtual simfw::Result onUnload(void) override;

private:
    /** @brief 心跳循环（跑在宿主线程池）：正常段 beat()，静默段什么都不发。 */
    void heartbeatLoop(void);
    /** @brief 通知心跳循环退出并等它真正结束（幂等）。 */
    void stopHeartbeatLoop(void);

    simfw::IPluginContext *ctx_ = nullptr;                      ///< 宿主上下文
    simfw::PluginState state_ = simfw::PluginState::Discovered;  ///< 生命周期状态
    simapi::PluginHeartbeatSender hb_;                          ///< 心跳发送器（自行 beat 用）
    std::atomic<bool> stop_{true};                              ///< 请求心跳循环退出
    std::future<void> worker_;                                  ///< 心跳循环任务（宿主线程池）
};

}  // namespace testhb
