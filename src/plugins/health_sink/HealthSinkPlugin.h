#pragma once

/**
 * @file HealthSinkPlugin.h
 * @brief 状态监控自测插件（id = "test.health.sink"）—— **健康表接收 / 落盘显示**。
 *
 * 只做“订阅 → 落盘”两件事，**不参与任何判定**：
 *   ① onInit 订阅 monitor.status 发布的 `PluginHealthTable`（主题 `monitor/plugin_health`）；
 *   ② 总线回调里只拷一份数据 + 累计计数（**不做文件 I/O**，避免拖住总线线程）；
 *   ③ 渲染任务（宿主线程池，1s 一拍）把「变化行 + 摘要行 + 周期全表快照」写进
 *        `<产物根>/config/logs/health_table.log`，
 *      每拍 flush()，供另一个控制台窗口 `Get-Content -Wait` 实时 tail
 *      （配套脚本：`scripts/open_health_demo.bat`）。
 *
 * 设计约定：
 *   - 文件内容是**纯英文 ASCII** —— 规避 PowerShell 5.1 按 GBK 解码 UTF-8 中文时乱码；
 *     控制台 / SimLogger 侧日志仍用中文（宿主启动时已把控制台码页切到 UTF-8）。
 *   - 单文件上限 16MB（与监控调试日志同口径），超限截断重开，避免长时间演示把盘写满。
 *   - 本插件自己也做“四步接入”（否则健康表里它自己那一行会一直是 NeverSeen）。
 */

#include "simapi/monitor_api.h"
#include "simfw/EventBus.h"
#include "simfw/IPlugin.h"
#include "simfw/IPluginContext.h"
#include "simfw/Types.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <string>

namespace healthsink {

/**
 * @brief 健康表显示插件：订阅健康表 → 落盘 → 另一窗口实时 tail。
 */
class HealthSinkPlugin : public simfw::IPlugin {
public:
    /** @brief 构造：初始为 Discovered，渲染线程停止标志置位。 */
    HealthSinkPlugin(void);
    /** @brief 虚析构（兜底停渲染线程并关文件）。 */
    virtual ~HealthSinkPlugin(void) override;

    /** @brief 插件唯一 id（须与 config/plugins.json 登记一致）。 */
    virtual const char *id(void) const override { return "test.health.sink"; }
    /** @brief 当前插件生命周期状态。 */
    virtual simfw::PluginState state(void) const override { return state_; }

    // ---- IPlugin 生命周期 ----
    /** @brief 装载：保存上下文并 hb_.bind()。 */
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    /** @brief 初始化：打开日志文件 + 订阅健康表 + 挂监控节拍。 */
    virtual simfw::Result onInit(void) override;
    /** @brief 启动：起渲染任务（心跳靠节拍自动上报）。 */
    virtual simfw::Result onStart(void) override;
    /** @brief 停止：停渲染线程、写结束标记、补发终态帧。 */
    virtual simfw::Result onStop(void) override;
    /** @brief 卸载：退订并清空上下文。 */
    virtual simfw::Result onUnload(void) override;

private:
    /** @brief 健康表一行的“展示视图”（只留落盘需要的字段）。 */
    struct RowView {
        simapi::PluginHealthObjKind kind = simapi::PluginHealthObjKind::Plugin;
        bool online = false;
        simfw::PluginState state = simfw::PluginState::Discovered;
        simapi::PluginHealthReason reason = simapi::PluginHealthReason::HeartbeatTimeout;
        uint64_t ageMs = 0;
    };

    /** @brief 总线回调：只拷贝数据 + 计数（不写文件）。 */
    void onHealthTable(const simapi::PluginHealthTable &table);
    /** @brief 渲染循环（跑在宿主线程池）：每 kRenderIntervalMs 落盘一次。 */
    void renderLoop(void);
    /** @brief 单拍渲染：算差异 → 写变化行/摘要行/周期快照。 */
    void renderOnce(void);
    /** @brief 通知渲染循环退出并等它真正结束（幂等）。 */
    void stopRenderLoop(void);

    /** @brief 确保 `<hostDir>/config/logs` 目录存在（已存在时忽略失败）。 */
    void ensureLogDir(void) const;
    /** @brief 打开日志文件；truncate=true 表示轮转重写（截断）。 */
    bool openLogFile(bool truncate);
    /** @brief 写一行（自动补 CRLF）；文件不可用时静默丢弃。 */
    void writeLine(const std::string &line);
    /** @brief 关闭日志文件。 */
    void closeLogFile(void);
    /** @brief 当前本地时间文本：`YYYY-MM-DD HH:MM:SS`。 */
    static std::string nowText(void);
    /** @brief 右补空格到指定宽度（纯 ASCII 表用）。 */
    static std::string padRight(const std::string &s, std::size_t width);
    /** @brief 相对 now 的毫秒数。 */
    static uint64_t steadyMsSince(const std::chrono::steady_clock::time_point &t);

    simfw::IPluginContext *ctx_ = nullptr;                       ///< 宿主上下文
    simfw::PluginState state_ = simfw::PluginState::Discovered;   ///< 生命周期状态
    simapi::PluginHeartbeatSender hb_;                           ///< 心跳发送器（四步接入）
    simfw::EventBus::Handle subTable_;                           ///< 健康表订阅句柄

    mutable std::mutex mu_;                    ///< 保护 table_ / haveTable_ / lastTableAt_
    bool haveTable_ = false;                   ///< 是否已收到过健康表
    simapi::PluginHealthTable table_;           ///< 最近一次收到的健康表
    std::chrono::steady_clock::time_point lastTableAt_{};  ///< 最近一次收到表时刻
    uint64_t tablesReceived_ = 0;              ///< 累计收到的表条数

    std::atomic<bool> stop_{true};             ///< 请求渲染循环退出
    std::future<void> worker_;                 ///< 渲染任务（宿主线程池）

    std::ofstream out_;                        ///< 落盘文件（append，二进制以免转换）
    std::string logPath_;                      ///< 落盘文件完整路径
    std::map<std::string, RowView> lastRows_;  ///< 上一次渲染的行快照（算差异用）
    uint64_t tick_ = 0;                        ///< 渲染拍数（1s 一拍）
    bool printedFirstTable_ = false;           ///< 是否已打印“首次收到表”
};

}  // namespace healthsink
