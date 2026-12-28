#pragma once

/**
 * @file monitor_api.h
 * @brief 状态监控插件对外接口（头 1/2）：主题 + 消息协议 + 心跳发送器 + 插件表工具。
 *
 * 本文件由原 4 个头合并精简而来，**只放类型与常量，不含运行逻辑**：
 *   §1 主题定义（5 个 topic 集中在此，改主题名只改这一处；含编译期空值/重复校验）
 *   §2 消息协议（心跳 / 节拍 / 健康表 / 显控 / 对端整表）
 *   §3 PluginHeartbeatSender —— 业务插件“四步接入”用的发布封装（header-only）
 *   §4 插件表工具 —— 从 CFG（config/plugins.json）派生插件 id 列表（兜底用）
 *
 * 约定：
 *   - 主题名是编译进二进制的，改名后收/发双方都要重新编译；
 *   - 业务代码不要硬编码主题字符串，统一用 `XxxEvent::topic()` 或 `kTopic*` 常量。
 */

#include <cstddef>
#include <string>
#include <vector>

namespace simapi {

// ===========================================================================
// §1 主题定义（5 个 topic；改主题名只改这一处）
// ===========================================================================

/** @brief 编译期字符串相等比较（用于 static_assert）。 */
constexpr bool topicStrEq(const char *a, const char *b) {
    if ((a == nullptr) || (b == nullptr)) {
        return a == b;
    }
    std::size_t i = 0;
    while ((a[i] != '\0') && (b[i] != '\0')) {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

/** @brief 编译期字符串非空判断。 */
constexpr bool topicStrNonEmpty(const char *s) {
    return (s != nullptr) && (s[0] != '\0');
}

// ---------------------------------------------------------------------------
// 一、监控相关主题（新增）
// ---------------------------------------------------------------------------

constexpr const char *kTopicMonitorTick = "simfw/monitor_tick";                  ///< 监控下发统一节拍
constexpr const char *kTopicPluginHeartbeat = "simfw/plugin_heartbeat";          ///< 插件上报心跳/状态
constexpr const char *kTopicDisplayBeat = "simfw/display_beat";                  ///< 显控报文（组件转发）
constexpr const char *kTopicPeerHealthTable = "simfw/peer_health_table";         ///< 对端整表（组件转发）
constexpr const char *kTopicPluginHealth = "monitor/plugin_health";              ///< 健康表（监控输出：原始全局视图）
constexpr const char *kTopicPluginHealthRouted = "monitor/plugin_health_routed"; ///< 按去向整理好的健康表（监控输出 → 网络组件）
//
// 注：本端插件“注册全集”**没有主题**。插件管理器已内嵌在框架里，直接调用框架 API
//     simfw::IPluginContext::listLoadedPluginIds() 获取即可（详见 §2 末尾说明）。

// ---------------------------------------------------------------------------
// 一（附）、外部链路角色（HELLO.role）—— 监控“按去向整理”时的目标标识
// ---------------------------------------------------------------------------

/**
 * @brief 外部链路角色（与 net.bridge 线协议 HELLO.role 同编码）。
 *
 * 监控插件本身不认识 TCP，但“把这行发给谁”是判定/整理的结果，必须有一个公共标识：
 * 这里把线协议的 3 个角色序号固化一份；net.bridge 侧用 static_assert 锁死二者一致
 * （见 WireProtocolLock.h），任何一边改动都会在编译期报错。
 */
constexpr uint32_t kLinkRoleDisplay = 1;      ///< 本端显控（DISPLAY_BEAT 上行）
constexpr uint32_t kLinkRolePeer = 2;         ///< 对端热备（PEER_TABLE 上行）
constexpr uint32_t kLinkRolePeerMonitor = 3;  ///< 对端监测软件（只收健康表下行）
constexpr uint32_t kLinkRoleBroadcast = 0;    ///< 广播：任何已握手连接都收（一般不用）

// ---------------------------------------------------------------------------
// 二、主题清单 + 自动校验
// ---------------------------------------------------------------------------

/** @brief 全部监控主题清单（新增主题时记得加进来，否则不会被校验覆盖）。 */
constexpr const char *kAllMonitorTopics[6] = {
    kTopicMonitorTick,
    kTopicPluginHeartbeat,
    kTopicDisplayBeat,
    kTopicPeerHealthTable,
    kTopicPluginHealth,
    kTopicPluginHealthRouted
};

/** @brief 监控主题总数。 */
constexpr std::size_t kAllMonitorTopicCount =
    sizeof(kAllMonitorTopics) / sizeof(kAllMonitorTopics[0]);

namespace detail {

/** @brief 编译期：全部主题非空。 */
constexpr bool topicsAllNonEmpty(const char *const *arr, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (!(topicStrNonEmpty(arr[i]))) {
            return false;
        }
    }
    return true;
}

/** @brief 编译期：主题两两不重复。 */
constexpr bool topicsAllUnique(const char *const *arr, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            if (topicStrEq(arr[i], arr[j])) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace detail

static_assert(detail::topicsAllNonEmpty(kAllMonitorTopics, kAllMonitorTopicCount),
              "simapi/MonitorPluginTopics.h: 存在空主题（topic 不能为空字符串）");
static_assert(detail::topicsAllUnique(kAllMonitorTopics, kAllMonitorTopicCount),
              "simapi/MonitorPluginTopics.h: 存在重复主题（topic 必须唯一，请检查新加的主题名）");

/**
 * @brief 运行期校验：返回重复的主题名（空列表=无冲突）。
 *
 * 编译期 static_assert 已保证唯一；本函数作为防御性检查，
 * 可在自测或插件启动自检时调用（例如断言返回为空）。
 */
inline std::vector<std::string> findDuplicateMonitorTopics(void) {
    std::vector<std::string> dup;
    for (std::size_t i = 0; i < kAllMonitorTopicCount; ++i) {
        for (std::size_t j = i + 1; j < kAllMonitorTopicCount; ++j) {
            if (!(topicStrEq(kAllMonitorTopics[i], kAllMonitorTopics[j]))) {
                continue;
            }
            bool exists = false;
            for (std::size_t k = 0; k < dup.size(); ++k) {
                if (dup[k] == kAllMonitorTopics[i]) {
                    exists = true;
                    break;
                }
            }
            if (!(exists)) {
                dup.push_back(kAllMonitorTopics[i]);
            }
        }
    }
    return dup;
}

}  // namespace simapi

// ===========================================================================
// §2 消息协议（心跳 / 节拍 / 健康表 / 显控 / 对端整表）
//     所有结构都自带 topic()，业务代码用 XxxEvent::topic() 取主题名。
// ===========================================================================

#include "simfw/Types.h"   // simfw::PluginState（插件生命周期状态）

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace simapi {

/** @brief 健康表中一行对象的类别。 */
enum class PluginHealthObjKind : int {
    Plugin = 0,       ///< 本端插件
    Display = 1,      ///< 本端接入的显控软件
    PeerHost = 2,     ///< 对端热备设备（整表代表）
    PeerPlugin = 3,   ///< 对端插件（来自对端同步表，信任对端自报）
    PeerDisplay = 4   ///< 对端显控行（来自对端同步表，信任对端自报）
};

/** @brief 健康表中一行对象的判定结论（离线原因分档）。 */
enum class PluginHealthReason : int {
    Online = 0,           ///< 在线
    NormalStop = 1,       ///< 已显式停止（收到 state=Stopped 的终态帧）
    Faulted = 2,          ///< 出错（收到 state=Faulted 的终态帧）
    HeartbeatTimeout = 3, ///< 心跳超时（≥offlineTimeout 未收到帧）
    NeverSeen = 4,        ///< 从未收到过任何帧（启动宽限后仍未见过）
    PeerTableTimeout = 5  ///< 对端整表超时（≥peerTableTimeout 未刷新，判对端离线）
};

/** @brief 对象类别转可读名（日志/展示用）。 */
inline const char *pluginHealthObjKindName(PluginHealthObjKind k) {
    switch (k) {
    case PluginHealthObjKind::Plugin: return "Plugin";
    case PluginHealthObjKind::Display: return "Display";
    case PluginHealthObjKind::PeerHost: return "PeerHost";
    case PluginHealthObjKind::PeerPlugin: return "PeerPlugin";
    case PluginHealthObjKind::PeerDisplay: return "PeerDisplay";
    default:
        break;
    }
    return "Unknown";
}

/** @brief 判定结论转可读名（日志/展示用）。 */
inline const char *pluginHealthReasonName(PluginHealthReason r) {
    switch (r) {
    case PluginHealthReason::Online: return "Online";
    case PluginHealthReason::NormalStop: return "NormalStop";
    case PluginHealthReason::Faulted: return "Faulted";
    case PluginHealthReason::HeartbeatTimeout: return "HeartbeatTimeout";
    case PluginHealthReason::NeverSeen: return "NeverSeen";
    case PluginHealthReason::PeerTableTimeout: return "PeerTableTimeout";
    default:
        break;
    }
    return "Unknown";
}

/**
 * @brief 监控下发的统一节拍（输入，事件总线）。
 *
 * 由监控插件（monitor.status）每秒发布一次；各被监控插件在 onInit 订阅本事件，
 * 收到后上报自己的心跳（推荐直接用 PluginHeartbeatSender::attachToTick()，
 * 无需自行实现定时器/线程）。
 *
 * 主题：simfw/monitor_tick
 *
 * 设计要点：时钟源与判定源同属监控插件（同一条 watchdog 线程），
 * 因此“监控停则 tick 与判定一起停”，不会出现“时钟停摆却误报全员离线”。
 */
struct MonitorTickEvent {
    uint64_t seq = 0;      ///< 拍序号（监控侧单调递增，从 1 起）
    uint64_t wallMs = 0;   ///< 下发时墙钟毫秒

    /** @brief 默认构造。 */
    MonitorTickEvent(void) {}

    /** @brief 便捷构造。 */
    MonitorTickEvent(uint64_t s, uint64_t w) : seq(s), wallMs(w) {}

    /** @brief 总线主题名。 */
    static const char *topic(void) { return kTopicMonitorTick; }
};

/**
 * @brief 本端插件心跳（输入，事件总线）。
 *
 * 外部约定：插件表中每个本端插件每 heartbeatInterval 向总线发布一条；
 * 监控模块以此刷新 lastSeen 与最近状态，按 3s 规则判定离线。
 *
 * 发布便利封装见 simapi/PluginHeartbeatSender.h：
 *   插件成员里放一个 PluginHeartbeatSender，onLoad 里 bind(ctx, 本插件id)，
 *   每秒只调一次 beat() 即可（无需手拼本结构体）。
 */
struct PluginHeartbeatEvent {
    std::string pluginId;        ///< 插件唯一 id，如 "simengine.core"
    simfw::PluginState state;    ///< 当前生命周期状态（Running/Stopped/Faulted…）
    uint64_t seq = 0;            ///< 本插件自增序号，可检测丢帧
    uint64_t wallMs = 0;         ///< 发布方墙钟毫秒（仅展示，判定不用它）
    uint64_t tickSeq = 0;        ///< 本次上报响应的 tick 序号（0=非 tick 驱动/手动发）

    /** @brief 默认构造：state=Discovered。 */
    PluginHeartbeatEvent(void) : state(simfw::PluginState::Discovered) {}

    /** @brief 便捷构造。 */
    PluginHeartbeatEvent(std::string pid, simfw::PluginState st,
                         uint64_t s = 0, uint64_t w = 0, uint64_t t = 0)
        : pluginId(std::move(pid)), state(st), seq(s), wallMs(w), tickSeq(t) {}

    /** @brief 总线主题名。 */
    static const char *topic(void) { return kTopicPluginHeartbeat; }
};

/**
 * @brief 健康表的一行。
 *
 * objId 编码约定（展示与去重用）：
 *   - 本端插件：pluginId，如 "simengine.core"
 *   - 本端显控：displayId，如 "DISPLAY-A"
 *   - 对端对象：fromHostId + "/" + 对端行 objId，如 "S/simengine.core"
 *
 * state 仅在 kind=Plugin / PeerPlugin 时有意义（填 PluginState）；
 * Display / PeerHost 行请填 PluginState::Discovered（0），判定看 online/reason。
 */
struct PluginHealthRow {
    std::string objId;                ///< 见上面编码约定
    PluginHealthObjKind kind = PluginHealthObjKind::Plugin;
    bool online = false;              ///< false=离线（看 reason 分档）
    simfw::PluginState state = simfw::PluginState::Discovered; ///< 最近已知状态
    PluginHealthReason reason = PluginHealthReason::HeartbeatTimeout; ///< 判定原因
    uint64_t lastSeenAgeMs = 0;       ///< 距最后有效输入（心跳/整表）的毫秒数

    /** @brief 默认构造。 */
    PluginHealthRow(void) {}

    /** @brief 便捷构造。 */
    PluginHealthRow(std::string id, PluginHealthObjKind k, bool on,
                    simfw::PluginState st, PluginHealthReason r, uint64_t age)
        : objId(std::move(id)), kind(k), online(on), state(st),
          reason(r), lastSeenAgeMs(age) {}
};

/**
 * @brief 统一健康表（输出；监控发布的内部 Topic）。
 *
 * fromHostId：本表观察视角所属的宿主（"M" 工作机 / "S" 热备机）。
 *
 * 去向：本表是**原始全局视图**，发布到内部 Topic（monitor/plugin_health），供本端消费方
 * （落盘 health_table.log / 观测插件 / 自测）使用；对外的“按去向裁剪版”由监控另外发布到
 * monitor/plugin_health_routed（见 RoutedHealthTable），网络组件只按连接角色原样转发。
 *
 * 职责边界：**“给谁发、发哪一版”是监控的判定结果** —— 含“给对端不得带 Peer\* 行”的
 * 防 M↔S 回环裁剪，全部在监控侧完成；网络组件不做任何业务性裁剪。
 *
 * 内容为**全局视图**（含本端插件/显控行，以及从对端同步来的 Peer* 行）。
 * 约定：kind 为 PeerHost/PeerPlugin/PeerDisplay 的行表示“从对端收到的信息”。
 */
struct PluginHealthTable {
    std::string fromHostId;                ///< 生成本表的宿主 id
    uint64_t tableSeq = 0;                 ///< 本宿主单调递增的表序号
    uint64_t tableWallMs = 0;              ///< 生成墙钟（毫秒）
    std::vector<PluginHealthRow> rows;     ///< 行集合（全局视图）

    /** @brief 默认构造。 */
    PluginHealthTable(void) {}

    /** @brief 便捷构造。 */
    PluginHealthTable(std::string host, uint64_t seq, uint64_t wall)
        : fromHostId(std::move(host)), tableSeq(seq), tableWallMs(wall) {}

    /** @brief 总线主题名（内部消费方订阅用）。 */
    static const char *topic(void) { return kTopicPluginHealth; }
};

/**
 * @brief 本端插件“注册全集”（监控基线）的获取方式 —— **框架 API 直取，不用事件主题**。
 *
 * 背景（历史方案已废弃并从此头删除）：
 *   早期版本用三个主题向“插件管理器插件”拉/推插件清单 ——
 *     simfw/plugin_table_request   （PluginTableRequestEvent：监控发请求）
 *     simfw/plugin_table_response  （PluginTableResponseEvent：管理器应答）
 *     simfw/plugin_table_changed   （PluginTableChangedEvent：管理器广播变更）
 *   现插件管理器已**内嵌到框架**（SimHost 的 PluginManager）中，不再是独立插件，
 *   框架本就提供只读查询接口，故这三个主题与对应结构全部删除。
 *
 * 替代方式（唯一数据源，插件侧即可调用）：
 *     std::vector<std::string> ids = ctx.listLoadedPluginIds();
 *   语义：返回“已装载进管理器”的插件 id **全集**（按 id 字典序，含调用者自身）；
 *         在 onStart() 里调用可看到本批全部插件（onLoad/onInit 期间后面的插件尚未登记）。
 *
 * 使用约定（监控插件按此实现，见 monitor_plugin.cpp::refreshBaselineFromApi）：
 *   ① 跳过空 id 与自身（监控不监控自己）；
 *   ② **不按 PluginState 过滤** —— 装载集即“在册全集”，健康度只由心跳/终态帧判定；
 *      若按 state 过滤会把“插件卡死但 state 仍为 Running”误判为在线；
 *   ③ 随插件装载/卸载自动增减行：每拍重取一次即可与启停“跟手”，无需变更通知主题。
 *
 * 其它宿主（插件管理器不在框架内）若确实需要走总线，请**自行定义主题名**，
 * 不要复用上述历史主题名，以免与已部署版本语义冲突。
 */

/**
 * @brief 显控报文（输入，事件总线）。
 *
 * 来源：内部网络组件从网络收到本端显控的每秒报文后，转发到内部 Topic。
 * 监控插件订阅后按“心跳型”判定（与插件事心跳同一套 1s/3s 规则）。
 *
 * 主题：simfw/display_beat
 */
struct DisplayBeatEvent {
    std::string displayId;  ///< 显控唯一标识（基线内按期判定；基线外见 displayAutoRegister）
    uint64_t seq = 0;       ///< 显控自增序号
    uint64_t wallMs = 0;    ///< 显控墙钟毫秒（仅展示）

    /** @brief 默认构造。 */
    DisplayBeatEvent(void) {}

    /** @brief 便捷构造。 */
    DisplayBeatEvent(std::string id, uint64_t s, uint64_t w)
        : displayId(std::move(id)), seq(s), wallMs(w) {}

    /** @brief 总线主题名。 */
    static const char *topic(void) { return kTopicDisplayBeat; }
};

/**
 * @brief 对端热备整表（输入，事件总线）。
 *
 * 来源：内部网络组件从网络收到对端同步表后，转发到内部 Topic。
 * 监控插件以此刷新“对端整表新鲜度”，超过 peerTableTimeoutMs 未刷新即判对端离线。
 *
 * 主题：simfw/peer_health_table
 */
struct PeerHealthTableEvent {
    PluginHealthTable table;   ///< 对端发来的健康表（信任对端自报内容）

    /** @brief 默认构造。 */
    PeerHealthTableEvent(void) {}

    /** @brief 便捷构造。 */
    explicit PeerHealthTableEvent(PluginHealthTable t) : table(std::move(t)) {}

    /** @brief 总线主题名。 */
    static const char *topic(void) { return kTopicPeerHealthTable; }
};

/**
 * @brief 按去向整理好的健康表（输出，事件总线；监控 → 内部网络组件）。
 *
 * 为什么需要：**“把这行发给谁、这一版带不带对端行”是监控的判定结果**。
 * 监控每拍按目标角色各整理一份，网络组件订阅后只按“连接角色 == targetRole”原样转发，
 * 自己不做任何过滤/裁剪（职责单一，判定口径只有一处）。
 *
 * 主题：monitor/plugin_health_routed
 *
 * targetRole 取值（见 kLinkRole*）：
 *   kLinkRoleDisplay     → 本端显控视图：本端插件/显控行 + 从对端同步来的 Peer\* 行（全局视图）
 *   kLinkRolePeer        → 对端热备视图：**已滤掉全部 Peer\* 行**（防 M↔S 表回环）
 *   kLinkRolePeerMonitor → 对端监测软件视图：全量全局视图（对方只想看，不回灌）
 *   kLinkRoleBroadcast   → 广播：任何已握手连接都收（保留语义，默认不发）
 *
 * 发布时机：与 monitor/plugin_health 同拍（每 reportEveryTicks 拍一次），
 * 且只发布 cfg.emitTo* 打开的目标；一个都不开时不发布任何分向表。
 */
struct RoutedHealthTable {
    uint32_t targetRole = kLinkRoleBroadcast;  ///< 目标链路角色（kLinkRole*）
    PluginHealthTable table;                   ///< 该去向专属的表内容

    /** @brief 默认构造。 */
    RoutedHealthTable(void) {}

    /** @brief 便捷构造。 */
    RoutedHealthTable(uint32_t role, PluginHealthTable t)
        : targetRole(role), table(std::move(t)) {}

    /** @brief 总线主题名（内部消费方订阅用）。 */
    static const char *topic(void) { return kTopicPluginHealthRouted; }
};

}  // namespace simapi

// ===========================================================================
// §3 PluginHeartbeatSender —— 业务插件“四步接入”用的心跳发布封装
//    ① 加成员 hb_   ② onLoad: hb_.bind(ctx, id())   ③ onInit: hb_.attachToTick(ctx)
//    ④ 停止前 hb_.beat(Stopped/Faulted) 补终态帧；卸载前 hb_.detachFromTick()
//    说明：节拍由监控统一下发（插件零定时器/零线程）；未 bind 时 beat() 安全忽略。
//    状态：用 hb_.setState(阶段) 界定“当前阶段”，此后每拍自动带上该状态；
//          终态（Stopped/Faulted）用 beat(state) 显式补帧，只发一次、之后锁存。
// ===========================================================================

#include "simfw/EventBus.h"
#include "simfw/IPluginContext.h"

#include <chrono>
#include <string>
#include <utility>

namespace simapi {

/**
 * @brief 插件心跳发送器。
 *
 * 典型用法见文件头注释；核心就两个接口：bind()（绑定一次）+ beat()（每秒一次）。
 */
class PluginHeartbeatSender {
public:
    /** @brief 空构造：未绑定，调用 beat() 无副作用。 */
    PluginHeartbeatSender(void) {}

    /** @brief 构造即绑定总线与本插件 id。 */
    PluginHeartbeatSender(simfw::IPluginContext &ctx, std::string pluginId) {
        bind(ctx, std::move(pluginId));
    }

    /**
     * @brief 绑定宿主上下文与本插件 id（建议在 onLoad 调用一次）。
     * @param ctx      插件上下文（提供 eventBus）
     * @param pluginId 本插件唯一 id，如 "simengine.core"；须与插件表登记一致
     */
    void bind(simfw::IPluginContext &ctx, std::string pluginId) {
        detachFromTick();                  // 换绑定时先退订旧上下文上的 tick
        ctx_ = &ctx;
        pluginId_ = std::move(pluginId);
        seq_ = 0;                          // 心跳序号从 1 重新开始
        tickSeq_ = 0;                      // 最近 tick 序号清零
        terminated_ = false;               // 新绑定：视为未进入终态
        curState_ = simfw::PluginState::Running;   // 当前状态复位（见 setState）
    }

    /**
     * @brief 挂到监控的统一节拍上（推荐）：每收到一拍自动 beat()。
     *
     * 插件因此不需要任何定时器/线程；节拍由监控插件（时钟源）下发。
     * 应在 bind() 之后、建议在 onInit 调用；重复调用幂等。
     * @param ctx 插件上下文（提供 eventBus）
     */
    void attachToTick(simfw::IPluginContext &ctx) {
        if (subTick_.id != 0) {
            return;                        // 已订阅，幂等返回
        }
        ctx_ = &ctx;                       // 记录上下文（未 bind 时 beat 会因 id 为空而跳过）
        subTick_ = ctx.eventBus().subscribe<MonitorTickEvent>(
            [this](const MonitorTickEvent &ev) {
                tickSeq_ = ev.seq;         // 记录响应的是第几拍
                beat(curState_);           // 每拍自动上报一次（带上当前状态）
            });
    }

    /** @brief 取消统一节拍订阅（请在 onUnload/析构前调用，避免回调悬空）。 */
    void detachFromTick(void) {
        if ((ctx_) && (subTick_.id != 0)) {
            ctx_->eventBus().unsubscribe(MonitorTickEvent::topic(), subTick_);
            subTick_ = simfw::EventBus::Handle();
        }
    }

    /** @brief 最近一次收到的 tick 序号（0=尚未收到；可用于自检链路）。 */
    uint64_t lastTickSeq(void) const { return tickSeq_; }

    /**
     * @brief 发布一条心跳/状态帧。
     *
     * 若已 attachToTick()，本函数由 tick 回调自动调用；
     * 也可自行调用（此时 tickSeq 保持最近值或 0）。
     *
     * 终态语义：一旦上报过 Stopped/Faulted，发送器进入“已终态”状态，
     * 之后所有 beat()（含 tick 自动触发）都会被忽略 —— 避免下一拍 tick
     * 又把 Running 覆盖回去，让监控收到的终态判定稳定生效。
     *
     * 状态来源（二选一）：
     *   - setState(x) 设定“当前状态”，节拍自动帧会带上它；
     *   - beat(x) 显式发一帧（终态帧必须这样发）。
     *
     * @param state 插件当前生命周期状态：
     *              - 正常运行：simfw::PluginState::Running
     *              - 停止/卸载前补发：simfw::PluginState::Stopped（终态帧）
     *              - 出错时补发：simfw::PluginState::Faulted（终态帧）
     */
    void beat(simfw::PluginState state) {
        if ((!(ctx_)) || (pluginId_.empty())) {
            return;                        // 未绑定：安全忽略
        }
        if (terminated_) {
            return;                        // 已进入终态：不再上报（防止被 tick 覆盖）
        }
        ++seq_;
        PluginHeartbeatEvent ev(pluginId_, state, seq_, wallClockMs(), tickSeq_);
        ctx_->eventBus().publish(ev);      // 主题自动取 PluginHeartbeatEvent::topic()
        if ((state == simfw::PluginState::Stopped) || (state == simfw::PluginState::Faulted)) {
            terminated_ = true;            // 终态帧只发一次，后续自动上报停止
        }
    }

    /** @brief 上报一帧“当前状态”（未调用 setState 时为 Running）。 */
    void beat(void) { beat(curState_); }

    /**
     * @brief 设置“当前状态”：此后所有自动上报（含节拍驱动）都带上它。
     *
     * 典型用法：onInit 时 setState(Initialized)、onStart 时 setState(Running)；
     * 终态仍用 beat(Stopped/Faulted) 显式补帧（并锁存）。未调用本函数时行为与旧版一致。
     */
    void setState(simfw::PluginState s) { curState_ = s; }

    /** @brief 当前状态（默认 Running）。 */
    simfw::PluginState state(void) const { return curState_; }

private:
    /** @brief 当前墙钟毫秒（仅作为展示用 wallMs，判定不依赖它）。 */
    static uint64_t wallClockMs(void) {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
    }

    simfw::IPluginContext *ctx_ = nullptr; ///< 绑定后的插件上下文
    std::string pluginId_;                 ///< 本插件 id
    uint64_t seq_ = 0;                     ///< 心跳序号（本类自动自增）
    uint64_t tickSeq_ = 0;                 ///< 最近收到的统一节拍序号
    bool terminated_ = false;              ///< 是否已上报过终态帧（之后停止自动上报）
    simfw::PluginState curState_ = simfw::PluginState::Running; ///< 当前状态（节拍自动帧带上）
    simfw::EventBus::Handle subTick_;      ///< MonitorTickEvent 订阅句柄
};

}  // namespace simapi

// ===========================================================================
// §4 插件表工具：从 CFG（<hostDir>/config/plugins.json）派生“插件 id 列表”
//    条目可能是插件 id 或 DLL 文件名 → 统一规范化（去目录前缀、去 .dll/.so 扩展名）
// ===========================================================================

#include "simfw/PluginLoadConfig.h"

#include <cstddef>
#include <string>
#include <vector>

namespace simapi {

/** @brief 判断字符串是否以 suffix 结尾（大小写敏感）。 */
inline bool endsWithExt(const std::string &s, const char *suffix) {
    const std::string suf(suffix);
    return (s.size() >= suf.size()) && 
           s.compare(s.size() - suf.size(), suf.size(), suf) == 0;
}

/**
 * @brief 规范化配置条目：去掉目录前缀；**仅**去掉动态库扩展名。
 *
 * 注意：不能按“最后一个点”去尾 —— 很多插件 id 自带点号（如 simengine.core、
 * cfg.only.plugin），那样会被误截断。只有以 .dll/.so/.dylib 结尾时才去扩展名。
 */
inline std::string normalizePluginEntry(const std::string &entry) {
    std::string e = entry;
    const std::size_t slash = e.find_last_of("/\\");
    if (slash != std::string::npos) {
        e = e.substr(slash + 1);
    }
    const char *exts[3] = {".dll", ".so", ".dylib"};
    for (std::size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        if (endsWithExt(e, exts[i])) {
            e = e.substr(0, e.size() - std::string(exts[i]).size());
            break;
        }
    }
    return e;
}

/**
 * @brief 读取 CFG 中的插件条目列表。
 *
 * 查找顺序：<hostDir>/config/plugins.json → <hostDir>/plugins.json
 *
 * @param hostDir 宿主目录（取自 IPluginContext::hostDirectory()）
 * @param out     输出：规范化后的条目（保持文件顺序）
 * @return true=成功读到至少一条
 */
inline bool loadPluginIdsFromConfig(const std::string &hostDir, std::vector<std::string> *out) {
    if (!(out)) {
        return false;
    }
    out->clear();
    const char *candidates[4] = {
        "/config/plugins.json", "\\config\\plugins.json",
        "/plugins.json",        "\\plugins.json"
    };
    const std::size_t count = sizeof(candidates) / sizeof(candidates[0]);
    for (std::size_t i = 0; i < count; ++i) {
        simfw::PluginLoadConfig plc;
        if ((!(simfw::loadPluginLoadConfigFile(hostDir + candidates[i], &plc).ok())) || (!(plc.hasEntries()))) {
            continue;
        }
        for (std::size_t k = 0; k < plc.entries.size(); ++k) {
            const std::string id = normalizePluginEntry(plc.entries[k]);
            if (!(id.empty())) {
                out->push_back(id);
            }
        }
        if (!(out->empty())) {
            return true;
        }
    }
    return false;
}

}  // namespace simapi
