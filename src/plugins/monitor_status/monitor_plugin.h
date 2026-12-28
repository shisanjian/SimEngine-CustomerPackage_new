#pragma once

/**
 * @file monitor_plugin.h
 * @brief 状态监控插件（id = "monitor.status"）—— 头 2/2：配置 + 类声明。
 *
 * 四个核心能力：initialize / detectLocal / detectPeer / report。
 * 统一节拍：watchdog 每拍发布 MonitorTickEvent，各插件订阅后自动上报心跳；
 *           时钟与判定同源 —— 监控停则 tick 与判定一起停，不会误报“全员离线”。
 * 本端插件表来源（**框架 API 直取**，不用任何“插件表”主题）：
 *           ① cfg.presetLocalPluginIds；② config/plugins.json（兜底初值）；
 *           ③ 运行期权威来源：IPluginContext::listLoadedPluginIds()（装载全集，周期重查）；
 *           ④ 终态帧触发的立即重查（resyncOnPluginStop）。
 * 对外收发：
 *   入向 —— 由“内部网络组件(net.bridge)”把显控报文/对端整表转成总线事件（本插件不监听端口）；
 *   出向 —— ① 本插件**按去向整理**好三份表（本端显控 / 对端热备 / 对端监测）发布到
 *           monitor/plugin_health_routed，net.bridge 按“连接角色 == targetRole”原样转发；
 *           ② 本插件**内建链路**（MonitorLink，见 MonitorLink.h）作为客户端**主动连**对端监测
 *           软件，把同一份分向表（targetRole == link.reportRole）直接投喂出去，并接收对端整表。
 *           收到后仍注入 simfw/peer_health_table —— 与走 net.bridge 完全同一条路，不新增主题。
 *   防回环裁剪（“给对端不得带 Peer* 行”）也在本插件完成，过滤口径只此一处。
 * 参数来源：内置默认值 ← 覆盖自 config/monitor.json（缺失则纯用内置默认）。
 */

#include "MonitorLink.h"          // 内建外部链路（主动连对端监测软件 / 可选监听）

#include "simapi/BusEvents.h"
#include "simapi/monitor_api.h"
#include "simfw/EventBus.h"
#include "simfw/IPlugin.h"
#include "simfw/IPluginContext.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace monitor {

/** @brief 监控插件的判定/上报参数（全部可配，含默认值）。 */
struct MonitorConfig {
    std::string localHostId = "M";            ///< 本端宿主标识（健康表 fromHostId）
    uint32_t heartbeatIntervalMs = 1000;      ///< 心跳间隔（watchdog 周期）
    uint32_t offlineTimeoutMs = 3000;         ///< 心跳型离线阈值（相对 lastSeen）
    int32_t debounceCount = 2;                ///< 心跳型防抖：连续 N 拍超时才落地
    uint32_t graceMs = 5000;                  ///< 启动宽限：从未收到过帧的行在此后上报 NeverSeen
    uint32_t peerTableTimeoutMs = 3000;       ///< 对端整表离线阈值（整表未刷新时长）
    uint32_t reportEveryTicks = 1;            ///< 周期全量上报：每 N 个 watchdog 拍一次；0=关闭周期上报
    uint32_t baselineRefreshTicks = 1;        ///< 基线重查：每 N 拍从框架 API 重取“装载全集”刷新基线；0=仅启动时取一次
    bool authoritativeBaseline = true;        ///< 默认**权威**：以框架装载集为准，删除基线外的本端插件行（卸载即消失）；false=只新增缺失行
    bool resyncOnPluginStop = true;           ///< 收到插件终态帧（Stopped/Faulted）时立即重查一次基线（不必等下一拍）
    int debugLog = 0;                         ///< 调试日志开关：1=开启，0=关闭（环境变量 SIMENGINE_DEBUG_LOG 优先）
    // ---- 对外去向（由监控决定“给谁发、发哪一版”；网络组件只按角色转发） ----
    bool emitToDisplay = true;                ///< 给本端显控发健康表（全局视图）
    bool emitToPeer = true;                   ///< 给对端热备发健康表（**裁掉 Peer\* 行**，防 M↔S 回环）
    bool emitToPeerMonitor = true;            ///< 给对端监测软件发健康表（全量全局视图）
    // ---- 本端显控基线 ----
    std::vector<std::string> displayIds;      ///< 本端显控期望清单（config/monitor.json 的 displayIds）
    bool displayAutoRegister = true;          ///< 基线外的显控首次上报即动态登记（显控多为后起/换 id）
    std::vector<std::string> presetLocalPluginIds; ///< 无宿主扩展时的后备插件表
    bool verbose = false;                     ///< true=输出更多过程日志
    // ---- 内建外部链路（MonitorLink：主动连对端监测软件 / 可选监听对端连入） ----
    // 默认 enabled=false —— 现场行为与“只由 net.bridge 转发”时完全一致；
    // 要“主动给对端提供信息”时打开，并填 peers（和/或 listenPort）。
    // link.hostId 为空时自动取 localHostId（HELLO.name 用它自报身份）。
    LinkConfig link;

    /**
     * @brief 默认配置：判定参数给全默认值，**显控清单默认空**（由 config/monitor.json 注入）。
     *
     * displayIds 为空且 displayAutoRegister=true（默认）时，任何合法显控的首次报文都会
     * 动态登记成一行，现场无需改配置即可看到显控；若希望“只认清单、清单外的显控一律
     * 不登记”（严格白名单），把 monitor.json 里的 displayAutoRegister 置 false。
     */
    MonitorConfig(void) {}
};

/**
 * @brief 本端插件表来源说明（**不含 C++ 回调注入**）。
 *
 * 顺序：
 *   ① cfg.presetLocalPluginIds（配置预设）；
 *   ② CFG 兜底：<hostDirectory>/config/plugins.json（见 monitor_api.h §4）；
 *   ③ **运行期权威来源（框架 API）**：ctx_->listLoadedPluginIds() —— 宿主 PluginManager
 *      的“装载集”（按 id 字典序，含自己）；它是“运行集”的超集，不会漏监控对象。
 *      启动时取一次建立/校正基线，之后每 cfg.baselineRefreshTicks 拍重查一次，
 *      插件装载/卸载自动跟手；不按 PluginState 过滤（避免“卡死仍 Running”的假在线）；
 *   ④ 卸载触发：收到插件终态帧（Stopped/Faulted）时立即重查一次
 *      （cfg.resyncOnPluginStop）。
 *
 * 已删除（本头不再出现，也无订阅）：
 *   T6 插件表请求 / T7 应答 / T8 变更广播 —— 插件管理器已内嵌在框架中，
 *   本插件改为直取框架 API：无总线往返、无 requestId、无重发与超时。
 */

/**
 * @brief 状态监控插件本体。
 *
 * 除 IPlugin 外还实现 MonitorLinkSink：内建链路（MonitorLink）在链路线程上回调进来，
 * 本插件负责“把收到的对端表注入总线”与“把分向表投喂给链路”。
 */
class MonitorPlugin : public simfw::IPlugin, public MonitorLinkSink {
public:
    MonitorPlugin(void);
    virtual ~MonitorPlugin(void) override;

    /** @brief 插件唯一 id（须与 plugins.json 中登记一致）。 */
    virtual const char *id(void) const override { return "monitor.status"; }
    /** @brief 当前插件生命周期状态。 */
    virtual simfw::PluginState state(void) const override { return state_; }

    // ---- IPlugin 生命周期 ----
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    virtual simfw::Result onInit(void) override;
    virtual simfw::Result onStart(void) override;
    virtual simfw::Result onStop(void) override;
    virtual simfw::Result onUnload(void) override;

    // ==================== 四个核心能力（v5.0 规格） ====================

    /**
     * @brief ① 初始化。
     *
     * 步骤：停旧资源 → 读配置 → 取本端插件表 + 显控表建监督表基线 →
     *       订阅输入（心跳/显控/对端表，见 onInit）→ 起 watchdog。
     *
     * @param cfg      判定/上报参数
     * @return 是否成功
     *
     * 可重复调用：重复调用会先干净停掉上一轮 watchdog 再重建。
     */
    bool initialize(const MonitorConfig &cfg = MonitorConfig());

    /**
     * @brief ② 自己状态检测：本端插件 + 显控（0..N，默认空；心跳型 1s/3s 判定）。
     *
     * 由两类入口驱动：
     *   - 事件回调（onLocalHeartbeat / onDisplayBeat）负责“刷新”；
     *   - watchdog 线程按 heartbeatIntervalMs 周期调用本函数做“超时判定”。
     *
     * @return true=本轮发生状态翻转（调用方通常随后 report()）
     */
    bool detectLocal(void);

    /**
     * @brief ③ 对端状态检测：对端热备整表（整表型判定）。
     *
     * 规则：对端整表（PeerHost 行的 lastSeen）超过 peerTableTimeoutMs 未刷新，
     *       则对端及其表内全部行判离线 PeerTableTimeout。
     * 表内各插件行的在线/状态直接信任对端自报，不单独逐行超时。
     *
     * @return true=本轮发生状态翻转
     */
    bool detectPeer(void);

    /**
     * @brief ④ 状态上报：组一张统一健康表（全局视图，含 peer 行）并发布两路 Topic。
     *   - monitor/plugin_health        原始全局视图（本端消费方：落盘/观测/自测）；
     *   - monitor/plugin_health_routed 按去向整理版（本端显控 / 对端热备 / 对端监测），
     *     网络组件只按“连接角色 == targetRole”原样转发；其中给对端的表已在本插件内
     *     **裁掉全部 Peer\* 行**（防 M↔S 回环）—— 过滤口径只此一处。
     * 调用时机：状态翻转即时 + 周期全量（cfg.reportEveryTicks）。
     */
    void report(void);

private:
    /** @brief 监督表的一行（内部表示，上报时转成 simapi::PluginHealthRow）。 */
    struct MonitoredRow {
        simapi::PluginHealthObjKind kind = simapi::PluginHealthObjKind::Plugin;
        std::string id;       ///< 输出用对象 id（本端=pluginId/displayId；对端=hostId/原objId）
        bool everSeen = false;                       ///< 是否收到过任何输入
        bool offline = false;                        ///< 当前是否离线
        simfw::PluginState state = simfw::PluginState::Discovered; ///< 最近状态(插件行用)
        simapi::PluginHealthReason reason = simapi::PluginHealthReason::Online;
        std::chrono::steady_clock::time_point lastSeen; ///< 最后输入时刻(steady)
        int32_t timeoutHits = 0;                     ///< 连续超时命中（防抖）
    };

    // ---- 输入回调（均由 eventpp 总线线程驱动） ----
    /**
     * @brief 本端插件心跳
     */
    void onLocalHeartbeat(const simapi::PluginHeartbeatEvent &ev);
    /** @brief simengine/state：与插件心跳同一套 3 秒超时，行 id 固定为 simengine/state。 */
    void onEngineState(const simapi::StateEvent &ev);
    /**
     * @brief 显控（内部网络组件转发）
     */
    void onDisplayBeat(const simapi::DisplayBeatEvent &ev);
    /**
     * @brief 对端整表（内部网络组件转发）
     */
    void onPeerTable(const simapi::PeerHealthTableEvent &ev);
    /** @brief 分向健康表（monitor/plugin_health_routed）：targetRole==link.reportRole 时投喂内建链路。 */
    void onRoutedHealthTable(const simapi::RoutedHealthTable &routed);

    // ---- 内建链路回调（MonitorLinkSink，在链路线程上触发） ----
    /** @brief 收到对端整表 → 注入 simfw/peer_health_table（与 net.bridge 同一条路）。 */
    virtual void onLinkTable(const std::string &fromHostId, const simapi::PluginHealthTable &table) override;
    /** @brief 链路握手完成 → 立即上报一拍，让新链路马上有数据。 */
    virtual void onLinkUp(const std::string &name, bool outbound) override;
    /** @brief 链路断开（记日志；重连由链路模块自己按退避安排）。 */
    virtual void onLinkDown(const std::string &name, bool outbound, const std::string &why) override;
    /** @brief 链路日志（level 0=info 1=warn 2=error）。 */
    virtual void onLinkLog(int level, const std::string &msg) override;

    // ---- 按去向整理健康表（判定与裁剪在监控侧；网络组件只按角色转发） ----
    /**
     * @brief 把一张“原始全局视图”按去向整理并发布到 monitor/plugin_health_routed。
     *
     * 去向与内容（targetRole 见 simapi::kLinkRole*）：
     *   kLinkRoleDisplay     → 全局视图（本端行 + Peer\* 行）
     *   kLinkRolePeer        → **裁掉全部 Peer\* 行**（防 M↔S 回环）
     *   kLinkRolePeerMonitor → 全局视图（观察者要完整拓扑）
     * 只发布 cfg_.emitTo* 打开的方向；一个都不开则不发布任何分向表。
     */
    void reportRouted(const simapi::PluginHealthTable &all);
    /** @brief 判断某行是否为“从对端收到的信息”（kind=Peer\*）。 */
    static bool isPeerRow(simapi::PluginHealthObjKind kind);
    /** @brief 链路角色的可读名（日志用）。 */
    static const char *roleText(uint32_t role);
    /**
     * @brief 用 <hostDir>/config/monitor.json 覆盖配置（内置默认 ← 文件）。
     *
     * 文件缺失/解析失败：保持传入值不变并提示（不致命）；
     * 字段类型不符：该字段保持默认；数值越界：退回保守值并在日志里说明。
     * 注：文件里的键**优先于**传入 cfg（插件自动初始化路径传的是全默认值，
     *     无法区分“显式设为默认值”与“没设”，故统一以文件为准）。
     */
    void applyConfigFile(MonitorConfig *cfg) const;

    // ---- 内部工具 ----
    static std::string keyOf(simapi::PluginHealthObjKind kind, const std::string &id);
    static bool startsWith(const std::string &s, const std::string &prefix);
    static uint64_t steadyMsBetween(const std::chrono::steady_clock::time_point &a,
                                    const std::chrono::steady_clock::time_point &b);
    static uint64_t wallClockMs(void);
    simapi::PluginHealthRow toHealthRow(const MonitoredRow &r,
                                        const std::chrono::steady_clock::time_point &now) const;
    void addBaseline(simapi::PluginHealthObjKind kind, const std::string &id);
    void logRowChange(const MonitoredRow &r, const char *stateText);

    /** @brief watchdog 主循环：周期判超时 + 周期全量上报 + 下发统一节拍。 */
    void watchdogLoop(void);
    /** @brief 下发一拍统一节拍（MonitorTickEvent）；由初始化与 watchdog 每拍调用。 */
    void publishTick(void);
    /**
     * @brief 从**框架 API** 取本端“装载全集”，刷新插件基线（替代原 T6/T7 总线请求）。
     *
     * 数据源：ctx_->listLoadedPluginIds()（宿主 PluginManager 的装载集，按 id 字典序，含自己）。
     * 处理：跳过空 id 与自身 → 交给 applyLocalPluginTable（刷新策略 cfg_.authoritativeBaseline）
     *       → 有变化时立即 report()。
     * 调用时机：initialize() 末尾一次；watchdog 每 cfg_.baselineRefreshTicks 拍一次；
     *           收到插件终态帧（Stopped/Faulted）且 cfg_.resyncOnPluginStop 时立即一次。
     * 同步完成：无总线往返、无 requestId、无重发与超时。
     */
    void refreshBaselineFromApi(void);
    /**
     * @brief 用“在册插件 id 全集”刷新本端插件行。
     * @param pluginIds     在册插件 id 全集（来自框架 API）
     * @param authoritative true=以全集为权威（删除不在全集中的本端插件行，卸载即消失）；
     *                      false=只新增缺失行，保留 CFG 期望行
     * @return 是否发生变化（有变化则应上报）
     */
    bool applyLocalPluginTable(const std::vector<std::string> &pluginIds, bool authoritative);
    /** @brief 添加基线行（不加锁版本；调用方须持有 mu_）。 */
    void addBaselineLocked(simapi::PluginHealthObjKind kind, const std::string &id);
    /**
     * @brief 按“调试开关”同步调试日志状态（每拍调用，支持重新初始化后切换）。
     *
     * 取值优先级：环境变量 SIMENGINE_DEBUG_LOG（1/0）> cfg_.debugLog。
     * 1 → DebugLog::start()（打开日志文件）；0 → DebugLog::stop()。幂等、无副作用。
     */
    void syncDebugLog(void);
    /** @brief 停 watchdog 线程（onStop / 重复 initialize 时调用）。 */
    void stopInternal(void);
    /** @brief 从总线上取消订阅。 */
    void unsubscribeAll(void);

    simfw::IPluginContext *ctx_ = nullptr;      ///< 宿主上下文
    simfw::PluginState state_ = simfw::PluginState::Discovered;

    mutable std::mutex mu_;                     ///< 保护 rows_/cfg_/初始化态（跨线程）
    std::map<std::string, MonitoredRow> rows_;  ///< 统一监督表（key=keyOf(kind,id)）
    MonitorConfig cfg_;
    std::atomic<bool> active_{false};           ///< initialize 成功且未停止
    std::atomic<bool> stop_{false};             ///< 请求 watchdog 退出
    std::thread watchdogThread_;                ///< 每 heartbeatIntervalMs 拍一次

    uint64_t tableSeq_ = 0;                     ///< 健康表序号（单调递增）
    uint64_t tickSeq_ = 0;                      ///< 统一下发的节拍序号（单调递增）
    std::chrono::steady_clock::time_point startedAt_; ///< 启动时刻（grace 用）

    simfw::EventBus::Handle subHeartbeat_;      ///< PluginHeartbeatEvent 订阅句柄
    simfw::EventBus::Handle subEngineState_;    ///< StateEvent（simengine/state）订阅句柄
    simfw::EventBus::Handle subDisplayBeat_;    ///< DisplayBeatEvent 订阅句柄
    simfw::EventBus::Handle subPeerTable_;      ///< PeerHealthTableEvent 订阅句柄
    simfw::EventBus::Handle subRouted_;         ///< RoutedHealthTable 订阅句柄（分向表 → 内建链路）
    MonitorLink link_;                          ///< 内建外部链路（主动连对端监测软件 / 可选监听）
};

}  // namespace monitor
