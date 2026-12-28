#pragma once

/**
 * @file NetBridgePlugin.h
 * @brief 内部网络组件（id = "net.bridge"）：TCP 接入 + 跨端数据桥接。
 *
 * 它在监控体系里的位置（链路的"网络那一跳"）：
 *
 *   TCP ⟶ 本插件 ──publish──▶ 事件总线 ──▶ monitor.status
 *   本端显控 DISPLAY_BEAT ────▶ simfw/display_beat（DisplayBeatEvent）
 *   对端热备 PEER_TABLE   ────▶ simfw/peer_health_table（PeerHealthTableEvent）
 *
 *   monitor.status ──monitor/plugin_health_routed──▶ 本插件 ──HEALTH_TABLE──▶ TCP
 *   （监控已按去向组好三份表：targetRole=1 本端显控 / 2 对端热备【已裁掉 Peer\* 行】/ 3 对端监测；
 *     本组件只按“连接角色 == targetRole”原样转发，不做任何业务性过滤/裁剪）
 *
 * 接入状态监控的方式：与其它业务插件一样"四步接入"（hb_.bind / attachToTick / setState / beat），
 * 因此本组件自己也会出现在 monitor.status 的健康表里。
 *
 * 线程：accept 线程 + 每连接 1 个 reader 线程 + 1 个 ping 线程，全部在 onStop 里 join；
 *      事件总线回调（分向健康表）在总线线程执行，只做"加锁 + 组帧 + 发送"。
 */

#include "WireServer.h"   // 必须最先：winsock2.h 要在 windows.h 之前

#include "BridgeConfig.h"
#include "WireProtocol.h"
#include "WireProtocolLock.h"   // 顺带在编译期锁死枚举序号

#include <simapi/monitor_api.h>
#include <simfw/IPlugin.h>
#include <simfw/IPluginContext.h>
#include <simfw/Types.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace netbridge {

/** @brief 一个对端连接的运行态（握手后信息 + 计数）。 */
struct BridgePeer {
    uint32_t id = 0;                 ///< 桥内部连接号
    std::string ip;                  ///< 对端 IP
    int port = 0;                    ///< 对端端口
    uint32_t role = 0;               ///< 0=未握手；否则 wire::Role*
    std::string name;                ///< HELLO.name（显控 id / 对端 hostId / 监测软件名）
    bool helloDone = false;          ///< 是否已握手
    uint64_t connectedMs = 0;        ///< 建连时刻（单调毫秒）
    uint64_t lastFrameMs = 0;        ///< 最近收到帧的时刻
    uint64_t recvFrames = 0;         ///< 收到的帧数
    uint64_t sentFrames = 0;         ///< 发出的帧数
    uint64_t beatFrames = 0;         ///< 收到的 DISPLAY_BEAT 数
    uint64_t tableFrames = 0;        ///< 收到的 PEER_TABLE 数
    uint64_t pongCount = 0;          ///< 收到的 PONG 数
    uint64_t lastBeatSeq = 0;        ///< 最近一次显控序号（诊断跳变）
};

/**
 * @brief 内部网络组件插件。
 *
 * 同时实现 WireServerSink：网络层在线程里回调进来，插件负责"翻译成总线事件"或"转发到网络"。
 */
class NetBridgePlugin : public simfw::IPlugin, public WireServerSink {
public:
    /** @brief 构造：未启动。 */
    NetBridgePlugin(void);
    /** @brief 析构：确保网络线程已收尾。 */
    virtual ~NetBridgePlugin(void) override;

    /** @brief 插件 id（须与 config/plugins.json 登记一致）。 */
    virtual const char *id(void) const override { return "net.bridge"; }
    /** @brief 当前生命周期状态。 */
    virtual simfw::PluginState state(void) const override { return state_; }

    // ---- IPlugin 生命周期 ----
    /** @brief 装载：读配置 + hb_.bind。 */
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    /** @brief 初始化：挂节拍 + 订阅 monitor/plugin_health。 */
    virtual simfw::Result onInit(void) override;
    /** @brief 启动：开监听 + 起 ping 线程。 */
    virtual simfw::Result onStart(void) override;
    /** @brief 停止：关网络 + 终态帧。 */
    virtual simfw::Result onStop(void) override;
    /** @brief 卸载：退订 + 清上下文。 */
    virtual simfw::Result onUnload(void) override;

    // ---- WireServerSink（accept/reader 线程回调） ----
    virtual void onWireConnected(uint32_t clientId, const std::string &peerIp, int peerPort) override;
    virtual void onWireFrame(uint32_t clientId, uint16_t msgType, const std::string &body) override;
    virtual void onWireDisconnected(uint32_t clientId, const std::string &why) override;
    virtual void onWireLog(int level, const std::string &message) override;

    /** @brief 实际监听端口（自测/日志用；0=未监听）。 */
    int listenPort(void) const { return server_.boundPort(); }
    /** @brief 当前在册连接数（自测用）。 */
    std::size_t peerCount(void) const;

private:
    /** @brief 处理 HELLO（唯一允许在握手前出现的报文）。 */
    void handleHello(uint32_t clientId, const std::string &body);
    /** @brief 处理 DISPLAY_BEAT：转成 simfw/display_beat 事件。 */
    void handleDisplayBeat(uint32_t clientId, const std::string &body);
    /** @brief 处理 PEER_TABLE：转成 simfw/peer_health_table 事件。 */
    void handlePeerTable(uint32_t clientId, const std::string &body);
    /** @brief 处理 BYE：对端主动告别。 */
    void handleBye(uint32_t clientId, const std::string &body);
    /** @brief 总线回调：monitor.status 发来的“按去向整理好的健康表”→ 按连接角色原样转发。 */
    void onRoutedTable(const simapi::RoutedHealthTable &routed);
    /** @brief 拒绝并断开：回一帧 ERROR 再关连接（握手失败/协议错统一走这里）。 */
    void rejectAndClose(uint32_t clientId, uint32_t code, const std::string &message);
    /** @brief ping/看护线程：定时探活、超时摘除。 */
    void pingLoop(void);

    /** @brief 发一帧并记数（失败只记日志，不抛）。 */
    void sendTo(uint32_t clientId, const std::string &frame, const std::string &what);
    /** @brief 取连接快照（加锁）。 */
    bool findPeer(uint32_t clientId, BridgePeer *out) const;
    /** @brief 记一帧收到（加锁）。 */
    void noteRecvFrame(uint32_t clientId);
    /** @brief 记一帧发出（加锁）。 */
    void noteSentFrame(uint32_t clientId);
    /** @brief 给刚握手的连接补发该角色的最近一张分向健康表（有则发，无则记一条日志）。 */
    void pushLatestTable(uint32_t clientId, uint32_t role);

    void log(const std::string &msg);
    void logWarn(const std::string &msg);
    void logError(const std::string &msg);

    simfw::IPluginContext *ctx_ = nullptr;                       ///< 宿主上下文
    simfw::PluginState state_ = simfw::PluginState::Discovered;  ///< 生命周期状态
    BridgeConfig cfg_;                                           ///< 配置
    simapi::PluginHeartbeatSender hb_;                           ///< 状态监控心跳发送器
    WireServer server_;                                          ///< TCP 服务端
    simfw::EventBus::Handle subHealth_;                          ///< monitor/plugin_health_routed 订阅句柄
    std::thread pingThread_;                                     ///< 探活/看护线程
    std::atomic<bool> stopPing_;                                 ///< 让 ping 线程退出
    std::atomic<bool> active_;                                   ///< true=可收发（onStop 后置 false）
    std::atomic<uint32_t> sessionSeq_;                           ///< HELLO_ACK.sessionId 分配器

    mutable std::mutex peersMutex_;                              ///< 保护 peers_ / lastTableByRole_
    std::map<uint32_t, BridgePeer> peers_;                       ///< 在册连接
    /// 每个去向最近一张分向健康表（key=targetRole）：新连接按自己的角色补发（握手后立刻有数据看）
    std::map<uint32_t, simapi::PluginHealthTable> lastTableByRole_;

    std::atomic<uint64_t> framesIn_;                             ///< 累计收帧
    std::atomic<uint64_t> framesOut_;                            ///< 累计发帧
    std::atomic<uint64_t> beatsIn_;                              ///< 累计显控 beat
    std::atomic<uint64_t> tablesIn_;                             ///< 累计对端整表
    std::atomic<uint64_t> healthOut_;                            ///< 累计转发健康表
    std::atomic<uint64_t> pingsOut_;                             ///< 累计发 PING
    std::atomic<uint64_t> rejects_;                              ///< 累计拒绝（握手失败/协议错）
};

}  // namespace netbridge
