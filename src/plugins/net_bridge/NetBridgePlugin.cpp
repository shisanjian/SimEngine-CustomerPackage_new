/**
 * @file NetBridgePlugin.cpp
 * @brief 内部网络组件（net.bridge）实现：TCP 服务端 + 总线双向桥接 + 状态监控接入。
 *
 * 数据流一览（与 WireProtocol.h 的报文一一对应）：
 *
 *   入向（TCP → 总线）
 *     HELLO        ──▶ 角色登记 + HELLO_ACK（不产生总线事件）
 *     DISPLAY_BEAT ──▶ publish simapi::DisplayBeatEvent     （monitor 判显控在线）
 *     PEER_TABLE   ──▶ publish simapi::PeerHealthTableEvent  （monitor 判对端整表新鲜）
 *     PING/BYE     ──▶ 回 PONG / 记日志并断开
 *
 *   出向（总线 → TCP）
 *     monitor/plugin_health_routed（simapi::RoutedHealthTable{targetRole, table}）
 *       └─ 连接角色 == targetRole → HEALTH_TABLE（内容原样，本组件不做任何裁剪）
 *            targetRole=1 本端显控（全局视图）/ 2 对端热备（monitor 已裁掉 Peer\* 行）/
 *            targetRole=3 对端监测（全量全局视图）；0=广播保留语义、默认不发。
 *
 * 安全与健壮性：
 *   - 未握手前只接受 HELLO；其它报文一律 ERROR + 断开；
 *   - 角色与报文严格配对（显控只能发 DISPLAY_BEAT，对端只能发 PEER_TABLE）；
 *   - PEER_TABLE.fromHostId == 本机 hostId → 视为回环，丢弃并告警（第二道防线）；
 *   - PING 探活 + 空闲/握手超时摘除，避免"半开连接"长期占位。
 */

#include "NetBridgePlugin.h"

#include <chrono>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

namespace netbridge {

namespace {

/** @brief 本组件在 plugins.json / 健康表里的 id。 */
const char *kPluginId = "net.bridge";

/** @brief 每隔多少次 PING 打一条汇总（约 30s 一条，避免刷屏）。 */
const uint64_t kSummaryEveryPings = 30;

/** @brief 去向角色的可读名（日志用；广播角色 wire::roleName 里没有，补一个）。 */
const char *roleText(uint32_t role) {
    return role == simapi::kLinkRoleBroadcast ? "broadcast" : wire::roleName(role);
}

// 注（v6 职责调整）：原先放在本组件里的“给谁发 / 发哪一版”判定已全部移交 monitor.status：
//   - 过滤口径、角色开关、按角色组帧（isPeerRow / roleWantsTable / encodeTableForRole）全部删除；
//   - 监控改为发布 monitor/plugin_health_routed（RoutedHealthTable{targetRole, table}）；
//   - 本组件只做“连接角色 == targetRole”的原样转发（见 onRoutedTable）。
}  // namespace

// ---------------------------------------------------------------------------
// 构造 / 析构
// ---------------------------------------------------------------------------

NetBridgePlugin::NetBridgePlugin(void)
    : stopPing_(false), active_(false), sessionSeq_(0), framesIn_(0), framesOut_(0),
      beatsIn_(0), tablesIn_(0), healthOut_(0), pingsOut_(0), rejects_(0) {}

NetBridgePlugin::~NetBridgePlugin(void) {
    // 双保险：正常路径已在 onStop 里收尾；这里防止"宿主直接析构"留下线程
    stopPing_.store(true);
    if (pingThread_.joinable()) {
        pingThread_.join();
    }
    server_.stop();
}

// ---------------------------------------------------------------------------
// 日志
// ---------------------------------------------------------------------------

void NetBridgePlugin::log(const std::string &msg) {
    if (ctx_) {
        ctx_->logInfo(std::string(kPluginId) + "：" + msg);
    }
}

void NetBridgePlugin::logWarn(const std::string &msg) {
    if (ctx_) {
        ctx_->logWarn(std::string(kPluginId) + "：" + msg);
    }
}

void NetBridgePlugin::logError(const std::string &msg) {
    if (ctx_) {
        ctx_->logError(std::string(kPluginId) + "：" + msg);
    }
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

simfw::Result NetBridgePlugin::onLoad(simfw::IPluginContext &ctx) {
    ctx_ = &ctx;
    state_ = simfw::PluginState::Loaded;
    hb_.bind(ctx, this->id());      // ② 绑定总线 + 自己的 id

    std::string note;
    loadBridgeConfig(ctx.hostDirectory(), &cfg_, &note);   // 返回 false 也不致命：用默认值继续
    if (!(note.empty())) {
        logWarn(note);
    }
    std::ostringstream oss;
    oss << "onLoad：配置=" << (cfg_.fromFile ? cfg_.configPath : std::string("<内置默认值>"))
        << "，hostId=" << cfg_.hostId << "，监听=" << cfg_.listenHost << ":" << cfg_.listenPort
        << (cfg_.enabled ? "" : "（enabled=false：本次不监听）");
    log(oss.str());
    return simfw::Result::success();
}

simfw::Result NetBridgePlugin::onInit(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "net.bridge：onInit 之前没有 onLoad");
    }
    hb_.attachToTick(*ctx_);                       // ③ 挂监控统一节拍
    hb_.setState(simfw::PluginState::Initialized);

    // monitor.status 的“按去向整理好的健康表” → 本组件 → TCP（出向唯一数据源）
    subHealth_ = ctx_->eventBus().subscribe<simapi::RoutedHealthTable>(
        [this](const simapi::RoutedHealthTable &t) { onRoutedTable(t); });

    state_ = simfw::PluginState::Initialized;
    log("onInit：已订阅 " + std::string(simapi::RoutedHealthTable::topic()) +
        "（monitor.status 按去向组好表，本组件只按连接角色转发）");
    return simfw::Result::success();
}

simfw::Result NetBridgePlugin::onStart(void) {
    if (!(ctx_)) {
        return simfw::Result::error(simfw::Status::BadState, "net.bridge：onStart 之前没有 onLoad");
    }
    active_.store(true);
    hb_.setState(simfw::PluginState::Running);
    state_ = simfw::PluginState::Running;

    if (!(cfg_.enabled)) {
        // 明确配置为不监听：桥"在册但空闲"，仍上报心跳，便于在健康表里看到它
        log("onStart：enabled=false，不启动网络监听（插件仍在册上报心跳）");
        return simfw::Result::success();
    }

    std::string err;
    if (!(server_.start(cfg_.listenHost, cfg_.listenPort, cfg_.maxClients, this, &err))) {
        logError("onStart：监听 " + cfg_.listenHost + ":" + std::to_string(cfg_.listenPort) +
                 " 失败：" + err);
        active_.store(false);
        state_ = simfw::PluginState::Faulted;
        hb_.beat(simfw::PluginState::Faulted);   // 终态帧：监控立即判 Faulted（此后不再上报）
        return simfw::Result::error(simfw::Status::Failed, "net.bridge：监听失败 " + err);
    }

    // 探活/看护线程：只管 PING 与超时摘除，不碰 socket 收发（收发在 reader 线程）
    stopPing_.store(false);
    pingThread_ = std::thread(&NetBridgePlugin::pingLoop, this);

    log("onStart：监听 " + cfg_.listenHost + ":" + std::to_string(server_.boundPort()) +
        "（hostId=" + cfg_.hostId + "，maxClients=" + std::to_string(cfg_.maxClients) +
        "，ping=" + std::to_string(cfg_.pingIntervalMs) + "ms，空闲超时=" +
        std::to_string(cfg_.idleTimeoutMs) + "ms）");
    return simfw::Result::success();
}

simfw::Result NetBridgePlugin::onStop(void) {
    // 顺序要紧：① 先禁止新事件进门 ② 停看护线程 ③ 发 BYE ④ 关网络（内部 join 全部 reader）
    active_.store(false);
    stopPing_.store(true);
    if (pingThread_.joinable()) {
        pingThread_.join();
    }

    const std::vector<uint32_t> ids = server_.clientIds();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        server_.send(ids[i], wire::encodeBye(0, "宿主停机：" + cfg_.hostId));
    }
    server_.stop();      // 关监听 + 关连接 + join accept/reader 线程

    // stop() 收场路径不回调 onWireDisconnected（见 WireServer.h），这里自行清表
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        if (!(peers_.empty())) {
            log("onStop：清理仍在册的连接 " + std::to_string(peers_.size()) + " 条");
        }
        peers_.clear();
    }

    hb_.beat(simfw::PluginState::Stopped);   // 终态帧：监控立即判 NormalStop
    state_ = simfw::PluginState::Stopped;
    log("onStop：网络已收尾（本次累计收帧 " + std::to_string(framesIn_.load()) + "，发帧 " +
        std::to_string(framesOut_.load()) + "，显控 beat " + std::to_string(beatsIn_.load()) +
        "，对端整表 " + std::to_string(tablesIn_.load()) + "，转发分向健康表 " +
        std::to_string(healthOut_.load()) + "，拒绝 " + std::to_string(rejects_.load()) + "）");
    return simfw::Result::success();
}

simfw::Result NetBridgePlugin::onUnload(void) {
    hb_.detachFromTick();                    // 必须退订，否则总线回调打到已销毁对象
    if ((ctx_) && (subHealth_.id != 0)) {
        ctx_->eventBus().unsubscribe(simapi::RoutedHealthTable::topic(), subHealth_);
        subHealth_ = simfw::EventBus::Handle();
    }
    server_.stop();                          // 幂等兜底
    if (ctx_) {
        ctx_->logInfo(std::string(kPluginId) + "：onUnload 完成（配置 " +
                      (cfg_.fromFile ? cfg_.configPath : std::string("<内置默认值>")) + "）");
    }
    state_ = simfw::PluginState::Stopped;
    ctx_ = nullptr;
    return simfw::Result::success();
}

// ---------------------------------------------------------------------------
// 网络回调（accept/reader 线程）
// ---------------------------------------------------------------------------

void NetBridgePlugin::onWireConnected(uint32_t clientId, const std::string &peerIp, int peerPort) {
    BridgePeer p;
    p.id = clientId;
    p.ip = peerIp;
    p.port = peerPort;
    p.connectedMs = steadyNowMs();
    p.lastFrameMs = p.connectedMs;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        peers_[clientId] = p;
    }
    log("新连接 #" + std::to_string(clientId) + " 来自 " + peerIp + ":" + std::to_string(peerPort) +
        "，等待 HELLO（" + std::to_string(cfg_.helloTimeoutMs) + "ms 内）");
}

void NetBridgePlugin::onWireFrame(uint32_t clientId, uint16_t msgType, const std::string &body) {
    if (!(active_.load())) {
        return;   // onStop 之后迟到的帧：丢弃，避免回写总线/网络
    }
    noteRecvFrame(clientId);
    framesIn_.fetch_add(1);

    BridgePeer p;
    if (!(findPeer(clientId, &p))) {
        return;   // 已摘除（stop 与 reader 竞争）：不处理
    }
    if (cfg_.logFrames) {
        log("收帧 #" + std::to_string(clientId) + "=" +
            (p.helloDone ? p.name : std::string("<未握手>")) + " " + wire::msgTypeName(msgType) +
            " body=" + std::to_string(body.size()) + "B");
    }

    // ---- 报文与角色严格配对 ----
    switch (msgType) {
    case wire::MsgHello:
        handleHello(clientId, body);      // 重复 HELLO 在内部拒绝
        break;
    case wire::MsgDisplayBeat:
        if (!(p.helloDone)) {
            rejectAndClose(clientId, wire::ErrHelloRequired, "未握手就发 DISPLAY_BEAT");
        } else if (p.role != wire::RoleDisplay) {
            rejectAndClose(clientId, wire::ErrBadRole,
                           std::string("角色 ") + wire::roleName(p.role) + " 不能发 DISPLAY_BEAT");
        } else {
            handleDisplayBeat(clientId, body);
        }
        break;
    case wire::MsgPeerTable:
        if (!(p.helloDone)) {
            rejectAndClose(clientId, wire::ErrHelloRequired, "未握手就发 PEER_TABLE");
        } else if (p.role != wire::RolePeer) {
            rejectAndClose(clientId, wire::ErrBadRole,
                           std::string("角色 ") + wire::roleName(p.role) + " 不能发 PEER_TABLE");
        } else {
            handlePeerTable(clientId, body);
        }
        break;
    case wire::MsgPing:
        sendTo(clientId, wire::encodePong(), "PONG");
        break;
    case wire::MsgPong: {
        std::lock_guard<std::mutex> lock(peersMutex_);
        std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
        if (it != peers_.end()) {
            it->second.pongCount += 1;
        }
        break;
    }
    case wire::MsgBye:
        handleBye(clientId, body);
        break;
    case wire::MsgHelloAck:  /* 共用分支 */
    case wire::MsgHealthTable:  /* 共用分支 */
    case wire::MsgError:
        // 这三类是"服务端 → 客户端"方向，客户端发来必是接线/版本错，明确拒绝
        rejectAndClose(clientId, wire::ErrBadRole,
                       std::string("客户端不应发送 ") + wire::msgTypeName(msgType));
        break;
    default:
        rejectAndClose(clientId, wire::ErrBadFrame, "未知报文类型 " + std::to_string(msgType));
        break;
    }
}

// ---------------------------------------------------------------------------
// 断开 / 日志 / 拒绝
// ---------------------------------------------------------------------------

void NetBridgePlugin::onWireDisconnected(uint32_t clientId, const std::string &why) {
    BridgePeer p;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
        if (it != peers_.end()) {
            p = it->second;
            peers_.erase(it);
            found = true;
        }
    }
    if (!(found)) {
        return;   // 未登记过（例如 onStop 抢先清表）
    }
    log("断开 #" + std::to_string(clientId) + " " +
        (p.helloDone ? p.name : std::string("<未握手>")) + "（" + p.ip + ":" +
        std::to_string(p.port) + "，原因：" + why + "；收 " + std::to_string(p.recvFrames) +
        " 帧，发 " + std::to_string(p.sentFrames) + " 帧，beat " + std::to_string(p.beatFrames) +
        "，整表 " + std::to_string(p.tableFrames) + "）");
}

void NetBridgePlugin::onWireLog(int level, const std::string &message) {
    if (level >= 2) {
        logError("WireServer：" + message);
    } else if (level == 1) {
        logWarn("WireServer：" + message);
    } else {
        log("WireServer：" + message);
    }
}

void NetBridgePlugin::rejectAndClose(uint32_t clientId, uint32_t code, const std::string &message) {
    rejects_.fetch_add(1);
    logWarn("拒绝 #" + std::to_string(clientId) + "（code=" + std::to_string(code) +
            "）：" + message);
    server_.send(clientId, wire::encodeError(code, message));
    server_.closeClient(clientId, "被拒绝：" + message);
}

// ---------------------------------------------------------------------------
// 连接小工具
// ---------------------------------------------------------------------------

std::size_t NetBridgePlugin::peerCount(void) const {
    std::lock_guard<std::mutex> lock(peersMutex_);
    return peers_.size();
}

bool NetBridgePlugin::findPeer(uint32_t clientId, BridgePeer *out) const {
    std::lock_guard<std::mutex> lock(peersMutex_);
    std::map<uint32_t, BridgePeer>::const_iterator it = peers_.find(clientId);
    if (it == peers_.end()) {
        return false;
    }
    if (out) {
        *out = it->second;
    }
    return true;
}

void NetBridgePlugin::noteRecvFrame(uint32_t clientId) {
    std::lock_guard<std::mutex> lock(peersMutex_);
    std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
    if (it != peers_.end()) {
        it->second.recvFrames += 1;
        it->second.lastFrameMs = steadyNowMs();
    }
}

void NetBridgePlugin::noteSentFrame(uint32_t clientId) {
    std::lock_guard<std::mutex> lock(peersMutex_);
    std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
    if (it != peers_.end()) {
        it->second.sentFrames += 1;
    }
}

void NetBridgePlugin::sendTo(uint32_t clientId, const std::string &frame, const std::string &what) {
    if (!(server_.send(clientId, frame))) {
        logWarn(std::string("发送失败（") + what + "，#" + std::to_string(clientId) +
                "）：连接可能已断开，等 reader 线程收尾");
        return;
    }
    noteSentFrame(clientId);
    framesOut_.fetch_add(1);
}

// ---------------------------------------------------------------------------
// 报文处理：HELLO / DISPLAY_BEAT / PEER_TABLE / BYE
// ---------------------------------------------------------------------------

void NetBridgePlugin::handleHello(uint32_t clientId, const std::string &body) {
    BridgePeer cur;
    if (!(findPeer(clientId, &cur))) {
        return;
    }
    // 握手拒绝统一走这里：先回 HELLO_ACK(rejected) 让对端看清原因再断开。
    // 为什么不是 ERROR？对端据 code 决定"改配置重试"还是"别重试"，HELLO_ACK 语义更明确。
    auto rejectHello = [this, clientId](const std::string &info) {
        server_.send(clientId, wire::encodeHelloAck(wire::AckRejected, 0, info));
        rejects_.fetch_add(1);
        logWarn("HELLO 拒绝 #" + std::to_string(clientId) + "：" + info);
        server_.closeClient(clientId, "HELLO 拒绝：" + info);
    };

    if (cur.helloDone) {
        rejectHello("本连接已握手，不再接受 HELLO");
        return;
    }
    uint32_t role = 0;
    uint32_t protoVer = 0;
    std::string name;
    if (!(wire::decodeHello(body, role, protoVer, name))) {
        rejectHello("HELLO 解码失败（body 长度 " + std::to_string(body.size()) + "）");
        return;
    }
    if (protoVer != wire::kVersion) {
        rejectHello("协议版本不支持：" + std::to_string(protoVer) + "（本桥 v" +
                    std::to_string(wire::kVersion) + "）");
        return;
    }
    if ((role != wire::RoleDisplay) && (role != wire::RolePeer) && (role != wire::RolePeerMonitor)) {
        rejectHello("未知角色 " + std::to_string(role));
        return;
    }
    if (name.empty()) {
        rejectHello("HELLO.name 为空（显控 id / 对端 hostId / 监测软件名必填）");
        return;
    }
    if ((role == wire::RoleDisplay) && (!(cfg_.displayAllowed(name)))) {
        rejectHello("显控 " + name + " 不在白名单 allowDisplayIds 内");
        return;
    }
    if ((role == wire::RolePeer) && (name == cfg_.hostId)) {
        // 对端填了本机 hostId：多半是两台机器配置抄错，早点拒掉比收一堆回环表强
        rejectHello("对端 hostId 与本机相同（" + name + "），疑似回环配置");
        return;
    }

    const uint32_t sessionId = sessionSeq_.fetch_add(1) + 1;
    sendTo(clientId, wire::encodeHelloAck(wire::AckOk, sessionId, "ok:" + cfg_.hostId), "HELLO_ACK");
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
        if (it != peers_.end()) {
            it->second.role = role;
            it->second.name = name;
            it->second.helloDone = true;
        }
    }
    log("HELLO 通过 #" + std::to_string(clientId) + "：" + wire::roleName(role) + " '" + name +
        "'（" + cur.ip + ":" + std::to_string(cur.port) + "，session=" + std::to_string(sessionId) +
        "）");

    // 新连接不必等下一个发布周期（默认 1s）才有数据看：按它的角色补发对应去向的表
    pushLatestTable(clientId, role);
}

void NetBridgePlugin::handleDisplayBeat(uint32_t clientId, const std::string &body) {
    std::string displayId;
    uint64_t seq = 0;
    uint64_t wallMs = 0;
    uint32_t flags = 0;
    if (!(wire::decodeDisplayBeat(body, displayId, seq, wallMs, flags))) {
        rejectAndClose(clientId, wire::ErrBadFrame, "DISPLAY_BEAT 解码失败");
        return;
    }
    BridgePeer cur;
    if (!(findPeer(clientId, &cur))) {
        return;
    }
    if ((displayId.empty()) || (displayId != cur.name)) {
        // 握手名与帧内 displayId 必须一致：否则 monitor 侧会出现"白名单里有 A、实际报 B"
        rejectAndClose(clientId, wire::ErrBadRole, "displayId '" + displayId +
                       "' 与 HELLO.name '" + cur.name + "' 不一致");
        return;
    }

    uint64_t beatCount = 0;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
        if (it != peers_.end()) {
            it->second.beatFrames += 1;
            it->second.lastBeatSeq = seq;
            beatCount = it->second.beatFrames;
        }
    }
    beatsIn_.fetch_add(1);
    if ((beatCount == 1) || (((flags) & (wire::BeatFlagOnline)) != 0)) {
        log("显控 " + displayId + " 上线/复位（seq=" + std::to_string(seq) + "，flags=" +
            std::to_string(flags) + "）");
    }
    ctx_->eventBus().publish(simapi::DisplayBeatEvent(displayId, seq, wallMs));
}

void NetBridgePlugin::handlePeerTable(uint32_t clientId, const std::string &body) {
    wire::Table t;
    if (!(wire::decodeTable(body, t))) {
        rejectAndClose(clientId, wire::ErrBadFrame, "PEER_TABLE 解码失败");
        return;
    }
    BridgePeer cur;
    if (!(findPeer(clientId, &cur))) {
        return;
    }
    if (t.fromHostId.empty()) {
        t.fromHostId = cur.name;   // 容错：对端忘填就用握手名，总比空着强
    }
    if (t.fromHostId == cfg_.hostId) {
        // 第二道防回环：本机 hostId 出现在对端整表里 → 一定是配置/接线把表绕回来了
        logWarn("丢弃回环整表：fromHostId=" + t.fromHostId + " 与本机相同（来自 " + cur.name + "）");
        return;
    }

    uint64_t tableCount = 0;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        std::map<uint32_t, BridgePeer>::iterator it = peers_.find(clientId);
        if (it != peers_.end()) {
            it->second.tableFrames += 1;
            tableCount = it->second.tableFrames;
        }
    }
    tablesIn_.fetch_add(1);
    if ((tableCount == 1) || (tableCount % 20 == 0)) {   // 对端约 3s 一张：首张 + 约每分钟一条
        log("收到对端整表 #" + std::to_string(tableCount) + "（fromHostId=" + t.fromHostId +
            "，rows=" + std::to_string(t.rows.size()) + "，tableSeq=" + std::to_string(t.tableSeq) +
            "）");
    }
    ctx_->eventBus().publish(simapi::PeerHealthTableEvent(wire::fromWire(t)));
}

void NetBridgePlugin::handleBye(uint32_t clientId, const std::string &body) {
    uint32_t reason = 0;
    std::string note;
    if (!(wire::decodeBye(body, reason, note))) {
        rejectAndClose(clientId, wire::ErrBadFrame, "BYE 解码失败");
        return;
    }
    log("对端告别 #" + std::to_string(clientId) + "（reason=" + std::to_string(reason) +
        "，note=" + note + "）");
    server_.send(clientId, wire::encodeBye(0, "已收到告别：" + cfg_.hostId));
    server_.closeClient(clientId, "对端 BYE：" + note);
}

// ---------------------------------------------------------------------------
// 出向：按去向转发健康表（内容由 monitor.status 组好）+ 探活看护
// ---------------------------------------------------------------------------

void NetBridgePlugin::onRoutedTable(const simapi::RoutedHealthTable &routed) {
    if (!(active_.load())) {
        return;   // 未启动/已停止：不落缓存也不转发
    }
    const uint32_t role = routed.targetRole;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        // 按去向缓存最近一张（新连接补发用，握手后立刻有数据看）
        lastTableByRole_[role] = routed.table;
    }

    // 组帧只做一次，同角色的连接共用同一份字节
    const std::string frame = wire::encodeTable(wire::toWire(routed.table), wire::MsgHealthTable);
    const std::vector<uint32_t> ids = server_.clientIds();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        BridgePeer p;
        if ((!(findPeer(ids[i], &p))) || (!(p.helloDone))) {
            continue;                        // 未握手：不发（避免喂给身份不明的连接）
        }
        if ((routed.targetRole != simapi::kLinkRoleBroadcast) && (p.role != role)) {
            continue;                        // 只发给“去向 == 本连接角色”的那一路
        }
        sendTo(ids[i], frame, "HEALTH_TABLE(" + std::string(roleText(role)) + ")");
        healthOut_.fetch_add(1);
    }
}

void NetBridgePlugin::pushLatestTable(uint32_t clientId, uint32_t role) {
    simapi::PluginHealthTable table;
    bool has = false;
    {
        std::lock_guard<std::mutex> lock(peersMutex_);
        std::map<uint32_t, simapi::PluginHealthTable>::const_iterator it = lastTableByRole_.find(role);
        if (it != lastTableByRole_.end()) {
            table = it->second;
            has = true;
        }
    }
    if (!(has)) {
        log("暂无 " + std::string(roleText(role)) + " 去向的健康表可补发（等 monitor.status 下一次发布，默认 1s 内）");
        return;
    }
    sendTo(clientId, wire::encodeTable(wire::toWire(table), wire::MsgHealthTable),
           "HEALTH_TABLE(" + std::string(roleText(role)) + "(补发))");
    healthOut_.fetch_add(1);
}

void NetBridgePlugin::pingLoop(void) {
    // 分片睡眠：stop 时最多等 50ms 就能退出，不必等满一个 PING 周期
    const int sliceMs = 50;
    const int slices = (cfg_.pingIntervalMs + sliceMs - 1) / sliceMs;
    uint64_t ticks = 0;

    while (!(stopPing_.load())) {
        for (int i = 0; (i < slices) && (!(stopPing_.load())); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(sliceMs));
        }
        if (stopPing_.load()) {
            break;
        }
        ++ticks;

        const uint64_t now = steadyNowMs();
        const std::vector<uint32_t> ids = server_.clientIds();
        for (std::size_t i = 0; i < ids.size(); ++i) {
            BridgePeer p;
            if (!(findPeer(ids[i], &p))) {
                continue;
            }
            if (!(p.helloDone)) {
                if (now >= p.connectedMs + static_cast<uint64_t>(cfg_.helloTimeoutMs)) {
                    logWarn("握手超时 #" + std::to_string(ids[i]) + "（" + p.ip + ":" +
                            std::to_string(p.port) + "，" + std::to_string(cfg_.helloTimeoutMs) +
                            "ms 内未收到 HELLO）");
                    server_.closeClient(ids[i], "握手超时");
                }
                continue;   // 未握手的连接只等 HELLO，不发 PING
            }
            if (now >= p.lastFrameMs + static_cast<uint64_t>(cfg_.idleTimeoutMs)) {
                logWarn("空闲超时 #" + std::to_string(ids[i]) + " " + p.name + "（" +
                        std::to_string(cfg_.idleTimeoutMs) + "ms 未收到任何帧）");
                server_.closeClient(ids[i], "空闲超时");
                continue;
            }
            sendTo(ids[i], wire::encodePing(), "PING");
            pingsOut_.fetch_add(1);
        }

        server_.pruneRetired();   // 回收已结束的 reader 线程（长跑不漏线程句柄）

        if (ticks % kSummaryEveryPings == 0) {
            log("心跳汇总：在册连接 " + std::to_string(peerCount()) + "，累计收帧 " +
                std::to_string(framesIn_.load()) + "，发帧 " + std::to_string(framesOut_.load()) +
                "，PING " + std::to_string(pingsOut_.load()) + "，显控 beat " +
                std::to_string(beatsIn_.load()) + "，对端整表 " + std::to_string(tablesIn_.load()) +
                "，转发分向健康表 " + std::to_string(healthOut_.load()) + "，拒绝 " +
                std::to_string(rejects_.load()));
        }
    }
}

// ===========================================================================
// 插件清单与工厂（DLL 导出三件套）
// ===========================================================================

namespace {

/** @brief 构造并返回本插件的静态清单信息。 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginManifest m;
    m.id = "net.bridge";
    m.name = "内部网络组件";
    m.version = "0.1.0";
    m.description = "TCP 接入显控/对端热备：HELLO+DISPLAY_BEAT+PEER_TABLE 上行，健康表下行（防回环）";
    m.abiVersion = simfw::kPluginAbiVersion;
#if defined(_WIN32)
    m.os = "windows";
#else
    m.os = "linux";
#endif
    m.arch = simfw::hostArch();
#if defined(__clang__)
    m.compiler = "mingw-clang";
#elif defined(__GNUC__)
    m.compiler = "gcc";
#else
    m.compiler = "unknown";
#endif
#ifdef NDEBUG
    m.buildType = "Release";
#else
    m.buildType = "Debug";
#endif
    m.dependencies = nullptr;   // 无强依赖；装载顺序由 plugins.json 决定（monitor.status 在前更佳）
    m.dependencyCount = 0;
    return &m;
}

/** @brief 工厂：创建内部网络组件实例。 */
simfw::IPlugin *createPlugin(void) {
    return new NetBridgePlugin();
}

/** @brief 工厂：销毁内部网络组件实例。 */
void destroyPlugin(simfw::IPlugin *p) {
    simfw::IPlugin *doomed = p;
    delete doomed;
    doomed = nullptr;
}

}  // namespace

}  // namespace netbridge

SIMFW_DECLARE_PLUGIN(netbridge::makeManifest, netbridge::createPlugin, netbridge::destroyPlugin)
