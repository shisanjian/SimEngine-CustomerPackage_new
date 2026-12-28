#pragma once

/**
 * @file MonitorLink.h
 * @brief 监控插件**内建的外部链路**（DDS 风格线协议 TCP 端点）—— 主动投喂 + 接收对端表。
 *
 * 定位（与 net.bridge 的分工，两者互补而非重复）：
 *   net.bridge     ：面向"外部接入件"（显控 / 对端热备 / 对端监测软件）的 TCP **服务端**，
 *                    把上行帧翻成总线事件、把监控的分向表按**连接角色**原样转发；
 *   monitor.linkout：监控**自己**作为客户端**主动连**对端监测软件（“对端也是这么连我们的”），
 *                    并可选监听对端连入（同一套端点，方向对称）。
 *
 * 主题（**不新增任何主题**，与既有链路共用）：
 *   发送 ← 订阅 monitor/plugin_health_routed（取 targetRole == link.reportRole 的那一份分片表）；
 *   接收 → 注入 simfw/peer_health_table（PeerHealthTableEvent）—— 与 net.bridge 收到对端整表后
 *          完全同一条路径，于是"对端状态"进表的逻辑只有一处（monitor 的 onPeerTable）。
 *
 * 报文（复用 simapi/link_wire.h，与 tools/external_sim/ddslike.py 逐字节对偶）：
 *   HELLO(role=3 peer_monitor, protoVer=1, name=本端 hostId)  ← 初始化报文（带 id 建链）
 *   HELLO_ACK(code, sessionId, "ok:<对端 hostId>")            ← 建链应答（code=1 表示被拒）
 *   HEALTH_TABLE                                              ← 上报报文（链路双向均可发）
 *   PING / PONG、BYE、ERROR                                   ← 保活 / 收尾 / 拒绝
 *
 * 防重复建链（对端互连必然出现）：若同一对端**已有入向连接**，出向连接在 HELLO_ACK 后
 *   主动放弃（发 BYE 关掉），保证同一对端只有一条链路、健康表不重复上报。
 *
 * 线程：accept 线程（仅 listenPort>0）+ 每连接 1 个 reader 线程 + 1 个看护线程
 *       （保活 PING、握手/空闲超时、出向退避重连），全部在 stop() 里 join。
 * 头文件刻意**不引入 winsock**（pimpl），避免影响包含顺序（winsock2.h 必须先于 windows.h）。
 */

#include <simapi/link_wire.h>
#include <simapi/monitor_api.h>

#include <cstdint>
#include <string>
#include <vector>

namespace monitor {

/** @brief 一条“主动连对端”的目标（monitor.json 的 link.peers[]）。 */
struct LinkPeerConfig {
    std::string id;    ///< 对端 hostId（期望值，用于日志；空=不校验）
    std::string host;  ///< 对端地址（IP 或域名）
    int port = 0;      ///< 对端端口
};

/**
 * @brief 链路配置（monitor.json 的 "link" 段）。
 *
 * 默认 **enabled=false**：不建链、不监听（单机自测行为与之前完全一致）；
 * 现场要"主动给对端提供信息"时，把 enabled 打开并填 peers（和/或 listenPort）。
 */
struct LinkConfig {
    bool enabled = false;                           ///< 总开关
    std::string hostId = "M";                       ///< 本端标识（HELLO.name；一般=localHostId）
    std::string listenHost = "0.0.0.0";             ///< 监听地址（"127.0.0.1"=只收本机）
    int listenPort = 0;                             ///< 监听端口；0=不监听（对端经 net.bridge 接入时用桥的端口）
    std::vector<LinkPeerConfig> peers;              ///< 主动连的对端列表（空=只监听）
    uint32_t reportRole = simapi::kLinkRolePeerMonitor;  ///< 用哪份分向表上报（默认 3=对端监测视图/全量全局）
    bool stripPeerRows = false;                     ///< true=上报前裁掉 Peer* 行（省带宽；防回环已由 onPeerTable 兜底）
    int connectTimeoutMs = 3000;                    ///< 主动 connect 超时
    int helloTimeoutMs = 3000;                      ///< 建链后多久内必须完成 HELLO/HELLO_ACK
    int idleTimeoutMs = 10000;                      ///< 多久没收到任何帧即判死连接
    int pingIntervalMs = 1000;                      ///< 保活 PING 间隔
    int reconnectMs = 2000;                         ///< 断线后首次重连等待
    int maxBackoffMs = 15000;                       ///< 退避上限（指数增长到此封顶）
    int maxLinks = 8;                               ///< 同时在册连接上限（含出向与入向）
};

/** @brief 链路事件回调（由监控插件实现；在链路线程上触发，实现方自行保证线程安全）。 */
class MonitorLinkSink {
public:
    virtual ~MonitorLinkSink(void) {}

    /** @brief 收到对端整表（已解码并转成框架结构）→ 实现方注入 simfw/peer_health_table。 */
    virtual void onLinkTable(const std::string &fromHostId, const simapi::PluginHealthTable &table) = 0;

    /** @brief 一条链路握手完成（可收发健康表）；实现方通常立即补发一拍。 */
    virtual void onLinkUp(const std::string &name, bool outbound) = 0;

    /** @brief 一条链路断开（why 说明原因，用于日志）。 */
    virtual void onLinkDown(const std::string &name, bool outbound, const std::string &why) = 0;

    /** @brief 链路日志：level 0=info 1=warn 2=error。 */
    virtual void onLinkLog(int level, const std::string &msg) = 0;
};

/**
 * @brief 监控内建链路端点：能主动连、能监听、能双向收发 HEALTH_TABLE。
 *
 * 生命周期：start() → …sendTable()… → stop()（stop 幂等，可反复 start/stop）。
 */
class MonitorLink {
public:
    /** @brief 构造：未启动。 */
    MonitorLink(void);
    /** @brief 析构：若仍运行则先 stop()。 */
    ~MonitorLink(void);

    MonitorLink(const MonitorLink &) = delete;
    MonitorLink &operator=(const MonitorLink &) = delete;

    /**
     * @brief 启动链路（按配置建监听 / 起出向重连线程 / 起看护线程）。
     * @param cfg  链路配置（enabled=false 时直接返回 true 且 running()==false）
     * @param sink 事件回调（须在 stop() 之前一直有效）
     * @param err  失败原因
     * @return true=已达"可运行"状态（含 enabled=false 的空转情形）
     */
    bool start(const LinkConfig &cfg, MonitorLinkSink *sink, std::string *err);

    /** @brief 停止：关监听 + 关所有连接 + join 全部自有线程。幂等。 */
    void stop(void);

    /** @brief 是否处于运行态（enabled 且已 start / 未 stop）。 */
    bool running(void) const;

    /** @brief 把一张健康表发给所有已握手的链路（同角色的连接共用一份字节）。 */
    void sendTable(const simapi::PluginHealthTable &table);

    /** @brief 在册链路数（含未握手）。 */
    std::size_t linkCount(void) const;
    /** @brief 已握手（可收发健康表）链路数。 */
    std::size_t readyCount(void) const;
    /** @brief 已握手链路的摘要文本（诊断/日志用，如 "out→S:6200[S]"）。 */
    std::string describe(void) const;

private:
    struct Impl;
    Impl *impl_;   ///< 隐藏 socket/线程细节（本头不引入 winsock）
};

}  // namespace monitor
