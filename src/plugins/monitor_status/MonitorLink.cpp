/**
 * @file MonitorLink.cpp
 * @brief 监控内建链路实现（见 MonitorLink.h 的定位与报文说明）。
 *
 * 实现取向与 net_bridge/WireServer.cpp 保持同一套做法（同一套坑、同一套解）：
 *   - 不用宿主线程池：accept/recv 是阻塞调用，塞进固定大小线程池会把工人占满；
 *   - 自有 std::thread：1 accept（可选）+ 每连接 1 reader + 1 看护，stop() 全部 join；
 *   - WSAStartup/WSACleanup 引用计数（本插件自成一份，避免插件间头文件耦合）；
 *   - 粘包/半包交给 simapi::wire::FrameStream（与 Python 侧逐字节对偶的同一实现）。
 */

#if !defined(_WIN32)
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#endif

#include "MonitorLink.h"

#include <simapi/link_wire_map.h>   // 线 ↔ 框架枚举映射（toWire / fromWire）

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <fcntl.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace monitor {

namespace {

// ---------------------------------------------------------------------------
// 平台封装（只在本 TU 内可见）
// ---------------------------------------------------------------------------

#if defined(_WIN32)
typedef SOCKET ml_socket_t;
const ml_socket_t kMlInvalidSock = INVALID_SOCKET;
typedef int ml_socklen_t;
#else
typedef int ml_socket_t;
const ml_socket_t kMlInvalidSock = -1;
typedef socklen_t ml_socklen_t;
#endif

/** @brief 单调时钟毫秒（不受系统时间跳变影响）。 */
uint64_t mlNowMs(void) {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

#if defined(_WIN32)

std::mutex g_mlWsaMutex;
int g_mlWsaRefs = 0;

/** @brief 首次调用做 WSAStartup；返回是否可用。 */
bool mlWsaAcquire(std::string *err) {
    std::lock_guard<std::mutex> lock(g_mlWsaMutex);
    if (g_mlWsaRefs > 0) {
        ++g_mlWsaRefs;
        return true;
    }
    WSADATA data;
    const int rc = ::WSAStartup(MAKEWORD(2, 2), &data);
    if (rc != 0) {
        if (err) {
            *err = "WSAStartup 失败，错误码 " + std::to_string(rc);
        }
        return false;
    }
    g_mlWsaRefs = 1;
    return true;
}

/** @brief 释放一次引用；减到 0 时 WSACleanup。 */
void mlWsaRelease(void) {
    std::lock_guard<std::mutex> lock(g_mlWsaMutex);
    if (g_mlWsaRefs > 0) {
        --g_mlWsaRefs;
        if (g_mlWsaRefs == 0) {
            (void)::WSACleanup();
        }
    }
}

std::string mlLastErr(void) { return "错误码 " + std::to_string(::WSAGetLastError()); }
int mlSockErr(void) { return ::WSAGetLastError(); }
bool mlIsInProgress(int code) { return code == WSAEWOULDBLOCK || code == WSAEINPROGRESS; }
bool mlIsRetryable(int code) {
    return (code == WSAEINTR) || (code == WSAEWOULDBLOCK) || (code == WSAECONNABORTED);
}
void mlSetNonBlocking(ml_socket_t s, bool on) {
    u_long mode = on ? 1 : 0;
    ::ioctlsocket(s, FIONBIO, &mode);
}

#else

bool mlWsaAcquire(std::string *) { return true; }
void mlWsaRelease(void) {}
std::string mlLastErr(void) { return "errno " + std::to_string(errno); }
int mlSockErr(void) { return errno; }
bool mlIsInProgress(int code) { return code == EINPROGRESS || code == EWOULDBLOCK || code == EAGAIN; }
bool mlIsRetryable(int code) { return code == EINTR || code == EAGAIN || code == EWOULDBLOCK; }
void mlSetNonBlocking(ml_socket_t s, bool on) {
    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return;
    }
    ::fcntl(s, F_SETFL, on ? ((flags) | (O_NONBLOCK)) : ((flags) & (~(O_NONBLOCK))));
}

#endif

/** @brief 给套接字设 TCP_NODELAY（小帧低延迟；失败不影响功能）。 */
void mlSetNoDelay(ml_socket_t s) {
    int one = 1;
    ::setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof(one));
}

/** @brief 关闭套接字（Windows 需 shutdown + closesocket）。 */
void mlClose(ml_socket_t s) {
    if (s == kMlInvalidSock) {
        return;
    }
#if defined(_WIN32)
    ::shutdown(s, SD_BOTH);
    (void)::closesocket(s);
#else
    ::shutdown(s, SHUT_RDWR);
    ::close(s);
#endif
}

/** @brief 收帧缓冲：单次 recv 上限（不影响单帧最大 1 MiB，FrameStream 会拼接）。 */
const std::size_t kMlRecvChunk = 8192;

}  // namespace

/** @brief 一条链路（入向或出向）运行态。 */
struct LinkState {
    uint32_t id = 0;                ///< 链路号（本插件内自增）
    bool outbound = false;          ///< true=我们主动连出去的
    ml_socket_t sock = kMlInvalidSock;
    std::string ip;                 ///< 对端 IP
    int port = 0;                   ///< 对端端口
    std::string peerName;           ///< 对端 hostId（入向：HELLO.name；出向：HELLO_ACK.info）
    std::string cfgId;              ///< 出向：配置里的对端 id（日志/配对用）
    bool helloDone = false;         ///< 入向=已收 HELLO；出向=已收 HELLO_ACK(code=0)
    uint64_t connectedMs = 0;       ///< 建连时刻
    uint64_t lastRecvMs = 0;        ///< 最近收到字节的时刻
    std::thread th;                 ///< reader 线程
    mutable std::mutex wmut;        ///< 保护 send 的写操作
    std::atomic<bool> closed;       ///< 已请求关闭
    std::atomic<bool> finished;     ///< reader 已跑到最后一行（可安全 join）
    uint64_t recvFrames = 0;        ///< 收帧数
    uint64_t sentFrames = 0;        ///< 发帧数
    uint64_t tablesIn = 0;          ///< 收到的健康表数
    uint64_t tablesOut = 0;         ///< 发出的健康表数
    uint64_t pongs = 0;             ///< 收到的 PONG 数

    LinkState(void) : closed(false), finished(false) {}
};

/** @brief 一个出向目标（主动连）的看护状态。 */
struct OutTargetState {
    LinkPeerConfig cfg;             ///< 目标配置
    uint64_t nextTryMs = 0;         ///< 下次允许尝试连接的时刻（退避）
    int backoffMs = 0;              ///< 当前退避时长（0=未失败过）
    uint32_t linkId = 0;            ///< 当前连接号（0=无活连接）
    int yields = 0;                 ///< 让位次数：对端已有另一条链路时本出向主动退让（退避随之放大）

    OutTargetState(void) {}
};

/** @brief MonitorLink 的实现体：网络线程、连接表、出向目标表都在这里。 */
struct MonitorLink::Impl {
    LinkConfig cfg;                             ///< 配置副本
    MonitorLinkSink *sink = nullptr;            ///< 事件回调
    std::string hostId = "M";                   ///< 本端标识（HELLO.name）

    std::atomic<bool> running;                  ///< 运行标志
    std::atomic<bool> stopReq;                  ///< 停止请求（线程看它退出）

    ml_socket_t listenSock = kMlInvalidSock;    ///< 监听套接字（listenPort=0 时不建）
    int boundPort = 0;                          ///< 实际监听端口
    std::thread acceptThread;                   ///< accept 线程

    std::atomic<uint32_t> nextLinkId;           ///< 链路号分配器
    std::atomic<uint32_t> sessionSeq;           ///< HELLO_ACK.sessionId 分配器
    mutable std::mutex linksMutex;              ///< 保护 links/retired
    std::map<uint32_t, std::shared_ptr<LinkState> > links;      ///< 在册链路
    std::vector<std::shared_ptr<LinkState> > retired;           ///< 已摘除待 join

    std::vector<std::shared_ptr<OutTargetState> > targets;      ///< 出向目标
    std::thread guardThread;                    ///< 看护线程（PING/超时/重连）

    std::atomic<uint64_t> framesIn;             ///< 累计收帧
    std::atomic<uint64_t> framesOut;            ///< 累计发帧
    std::atomic<uint64_t> tablesIn;             ///< 累计收表
    std::atomic<uint64_t> tablesOut;            ///< 累计发表
    std::atomic<uint64_t> reconnects;           ///< 累计重连尝试

    /** @brief 构造：未启动。 */
    Impl(void) : running(false), stopReq(false), nextLinkId(0), sessionSeq(0),
             framesIn(0), framesOut(0), tablesIn(0), tablesOut(0), reconnects(0) {}

    // ---- 生命周期 ----
    bool startAll(std::string *err);
    void stopAll(void);

    // ---- 线程主循环 ----
    void acceptLoop(void);
    void guardLoop(void);
    void readerLoop(std::shared_ptr<LinkState> l);

    // ---- 连接登记 / 摘除 ----
    bool adoptSocket(ml_socket_t s, const std::string &ip, int port, bool outbound,
                     const std::string &cfgId, std::shared_ptr<LinkState> *out);
    void dropLink(uint32_t linkId, const std::string &why);
    void pruneRetired(void);
    std::shared_ptr<LinkState> findLink(uint32_t linkId) const;
    std::vector<std::shared_ptr<LinkState> > snapshot(void) const;
    std::size_t countLocked(bool readyOnly) const;
    bool hasInboundFrom(const std::string &peerName) const;

    // ---- 收发 ----
    bool sendRaw(const std::shared_ptr<LinkState> &l, const std::string &frame, const char *what);
    void sendHello(const std::shared_ptr<LinkState> &l);
    void onFrame(const std::shared_ptr<LinkState> &l, uint16_t msgType, const std::string &body);
    void handleHello(const std::shared_ptr<LinkState> &l, const std::string &body);
    void handleHelloAck(const std::shared_ptr<LinkState> &l, const std::string &body);
    void handleTable(const std::shared_ptr<LinkState> &l, const std::string &body);

    // ---- 出向 ----
    bool connectOne(const std::shared_ptr<OutTargetState> &t, std::string *err);
    void noteOutboundDown(uint32_t linkId);
    /** @brief 入向握手成功时调用：让同名的出向链路退让（同一对端只保留一条链路）。 */
    void yieldOutboundTo(const std::string &peerName);

    /** @brief 统一日志出口（带 "链路" 前缀，走 host 日志）。 */
    void log(int level, const std::string &msg);
};

// ===========================================================================
// MonitorLink 公开接口
// ===========================================================================

MonitorLink::MonitorLink(void) : impl_(new Impl()) {}

MonitorLink::~MonitorLink(void) {
    if (impl_ != nullptr) {
        impl_->stopAll();
        delete impl_;
        impl_ = nullptr;
    }
}

bool MonitorLink::start(const LinkConfig &cfg, MonitorLinkSink *sink, std::string *err) {
    if (impl_ == nullptr) {
        if (err) {
            *err = "MonitorLink 未构造";
        }
        return false;
    }
    impl_->stopAll();                      // 幂等：重复 start 先停掉上一轮线程
    impl_->cfg = cfg;
    impl_->sink = sink;
    impl_->hostId = cfg.hostId.empty() ? std::string("M") : cfg.hostId;

    if (!(cfg.enabled)) {
        impl_->log(0, "外部链路未启用（monitor.json 的 link.enabled=false）：不监听、不主动连接");
        if (err) {
            err->clear();
        }
        return true;                       // 空转：running()==false，行为与接入前一致
    }
    if (sink == nullptr) {
        if (err) {
            *err = "链路回调为空";
        }
        return false;
    }
    return impl_->startAll(err);
}

void MonitorLink::stop(void) {
    if (impl_ != nullptr) {
        impl_->stopAll();
    }
}

bool MonitorLink::running(void) const { return impl_ != nullptr && impl_->running.load(); }

void MonitorLink::sendTable(const simapi::PluginHealthTable &table) {
    if ((impl_ == nullptr) || (!(impl_->running.load()))) {
        return;                            // 未启用/未启动：静默跳过（调用方无须判断）
    }
    simapi::PluginHealthTable payload = table;
    if (impl_->cfg.stripPeerRows) {
        // 可选裁剪：Peer* 行是“从对端收来的行”，回传给对端没有意义（省带宽）。
        // 注意：不裁也不会回环 —— monitor 的 onPeerTable 本就跳过对端表里的 Peer* 行。
        std::vector<simapi::PluginHealthRow> kept;
        kept.reserve(payload.rows.size());
        for (std::size_t i = 0; i < payload.rows.size(); ++i) {
            const simapi::PluginHealthObjKind k = payload.rows[i].kind;
            if ((k == simapi::PluginHealthObjKind::PeerHost) || (k == simapi::PluginHealthObjKind::PeerPlugin) || (k == simapi::PluginHealthObjKind::PeerDisplay)) {
                continue;
            }
            kept.push_back(payload.rows[i]);
        }
        payload.rows.swap(kept);
    }

    // 组帧只做一次：同一份字节发给所有已握手链路
    const std::string frame =
        simapi::wire::encodeTable(simapi::wire::toWire(payload), simapi::wire::MsgHealthTable);
    const std::vector<std::shared_ptr<LinkState> > snap = impl_->snapshot();
    for (std::size_t i = 0; i < snap.size(); ++i) {
        if (!(snap[i]->helloDone)) {
            continue;                      // 未握手：不发（身份未定）
        }
        if (impl_->sendRaw(snap[i], frame, "HEALTH_TABLE(linkout)")) {
            impl_->tablesOut.fetch_add(1);
        }
    }
}

std::size_t MonitorLink::linkCount(void) const {
    if (impl_ == nullptr) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(impl_->linksMutex);
    return impl_->countLocked(false);
}

std::size_t MonitorLink::readyCount(void) const {
    if (impl_ == nullptr) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(impl_->linksMutex);
    return impl_->countLocked(true);
}

std::string MonitorLink::describe(void) const {
    if (impl_ == nullptr) {
        return std::string();
    }
    const std::vector<std::shared_ptr<LinkState> > snap = impl_->snapshot();
    std::string out;
    for (std::size_t i = 0; i < snap.size(); ++i) {
        const LinkState &l = *snap[i];
        if (!(out.empty())) {
            out += "，";
        }
        out += (l.outbound ? "out→" : "in←");
        out += l.ip + ":" + std::to_string(l.port);
        if (!(l.peerName.empty())) {
            out += "[" + l.peerName + "]";
        }
        if (!(l.helloDone)) {
            out += "(未握手)";
        }
    }
    return out.empty() ? std::string("<无>") : out;
}

// ===========================================================================
// Impl：启动 / 停止 / 日志
// ===========================================================================

void MonitorLink::Impl::log(int level, const std::string &msg) {
    if (sink != nullptr) {
        sink->onLinkLog(level, msg);
    }
}

bool MonitorLink::Impl::startAll(std::string *err) {
    if (!(mlWsaAcquire(err))) {
        return false;
    }

    // ---- ① 出向目标：过滤非法项（host 空 / 端口越界直接忽略并提示） ----
    targets.clear();
    for (std::size_t i = 0; i < cfg.peers.size(); ++i) {
        const LinkPeerConfig &p = cfg.peers[i];
        if ((p.host.empty()) || (p.port <= 0) || (p.port > 65535)) {
            log(1, "忽略非法对端配置（host 为空或端口越界）：" +
                       (p.id.empty() ? p.host : p.id) + ":" + std::to_string(p.port));
            continue;
        }
        std::shared_ptr<OutTargetState> t(new OutTargetState());
        t->cfg = p;
        targets.push_back(t);
    }

    stopReq.store(false);
    running.store(true);

    // ---- ② 监听（可选：listenPort=0 表示只做出向，不接对端连入） ----
    if (cfg.listenPort > 0) {
        char portText[16];
        (void)std::snprintf(portText, sizeof(portText), "%d", cfg.listenPort);
        addrinfo hints;
        (void)std::memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        hints.ai_flags = AI_PASSIVE;
        addrinfo *res = nullptr;
        const char *hostArg = cfg.listenHost.empty() ? nullptr : cfg.listenHost.c_str();
        const int gai = ::getaddrinfo(hostArg, portText, &hints, &res);
        if (gai != 0) {
            log(1, "监听地址解析失败（host=" + cfg.listenHost + "）：返回值 " + std::to_string(gai));
        } else {
            std::string lastErr;
            for (addrinfo *it = res; it != nullptr; it = it->ai_next) {
                ml_socket_t s = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
                if (s == kMlInvalidSock) {
                    lastErr = mlLastErr();
                    continue;
                }
#if defined(_WIN32)
                {
                    BOOL exclusive = TRUE;
                    ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                                 reinterpret_cast<const char *>(&exclusive), sizeof(exclusive));
                }
#endif
                if (::bind(s, it->ai_addr, static_cast<ml_socklen_t>(it->ai_addrlen)) != 0) {
                    lastErr = "bind 失败：" + mlLastErr();
                    mlClose(s);
                    continue;
                }
                if (::listen(s, SOMAXCONN) != 0) {
                    lastErr = "listen 失败：" + mlLastErr();
                    mlClose(s);
                    continue;
                }
                listenSock = s;
                boundPort = cfg.listenPort;
                break;
            }
            ::freeaddrinfo(res);
            if (listenSock == kMlInvalidSock) {
                log(1, "监听失败 " + cfg.listenHost + ":" + portText + "（" + lastErr +
                           "）—— 仅保留出向主动连接");
            }
        }
    }

    // ---- ③ 线程：看护（保活/超时/重连）+ accept（若在监听） ----
    guardThread = std::thread(&MonitorLink::Impl::guardLoop, this);
    if (listenSock != kMlInvalidSock) {
        acceptThread = std::thread(&MonitorLink::Impl::acceptLoop, this);
    }

    {
        std::string text = "外部链路已启动：本端ID=" + hostId + "，监听=";
        if (listenSock != kMlInvalidSock) {
            text += cfg.listenHost + ":" + std::to_string(boundPort);
        } else {
            text += "<关>";
        }
        text += "，主动连 " + std::to_string(targets.size()) + " 个对端";
        for (std::size_t i = 0; i < targets.size(); ++i) {
            text += "（" + targets[i]->cfg.host + ":" + std::to_string(targets[i]->cfg.port) +
                    (targets[i]->cfg.id.empty() ? std::string() : ("/" + targets[i]->cfg.id)) + "）";
        }
        log(0, text);
    }
    if (err) {
        err->clear();
    }
    return true;
}

void MonitorLink::Impl::stopAll(void) {
    const bool wasRunning = running.load();
    const bool hadListen = (listenSock != kMlInvalidSock);
    bool hadLinks = false;
    {
        std::lock_guard<std::mutex> lock(linksMutex);
        hadLinks = (!(links.empty())) || (!(retired.empty()));
    }
    if ((!(wasRunning)) && (!(hadListen)) && (!(hadLinks)) && (!(acceptThread.joinable())) && (!(guardThread.joinable()))) {
        return;                            // 从未启动 或 已彻底停过：幂等返回
    }

    stopReq.store(true);

    // ① 关监听：让阻塞中的 accept() 立刻返回
    const ml_socket_t ls = listenSock;
    listenSock = kMlInvalidSock;
    if (ls != kMlInvalidSock) {
        mlClose(ls);
    }

    // ② 关所有链路：让阻塞中的 recv() 返回，并全部转入待 join
    {
        std::lock_guard<std::mutex> lock(linksMutex);
        for (std::map<uint32_t, std::shared_ptr<LinkState> >::iterator it = links.begin();
             it != links.end(); ++it) {
            it->second->closed.store(true);
            mlClose(it->second->sock);
            it->second->sock = kMlInvalidSock;
            retired.push_back(it->second);
        }
        links.clear();
    }

    // ③ join accept / guard
    if (acceptThread.joinable()) {
        acceptThread.join();
    }
    if (guardThread.joinable()) {
        guardThread.join();
    }

    // ④ join 全部 reader
    std::vector<std::shared_ptr<LinkState> > pending;
    {
        std::lock_guard<std::mutex> lock(linksMutex);
        pending.swap(retired);
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
        if (pending[i]->th.joinable()) {
            pending[i]->th.join();
        }
    }

    targets.clear();
    running.store(false);
    boundPort = 0;
    if ((wasRunning) || (hadListen)) {
        log(0, "外部链路已停止（累计收帧 " + std::to_string(framesIn.load()) + "，发帧 " +
                   std::to_string(framesOut.load()) + "，收表 " + std::to_string(tablesIn.load()) +
                   "，发表 " + std::to_string(tablesOut.load()) + "）");
    }
    mlWsaRelease();
}

// ===========================================================================
// Impl：连接登记 / 摘除
// ===========================================================================

bool MonitorLink::Impl::adoptSocket(ml_socket_t s, const std::string &ip, int port, bool outbound,
                                    const std::string &cfgId, std::shared_ptr<LinkState> *out) {
    std::lock_guard<std::mutex> lock(linksMutex);
    const std::size_t cap = static_cast<std::size_t>(cfg.maxLinks > 0 ? cfg.maxLinks : 8);
    if (links.size() >= cap) {
        return false;                      // 上限：调用方负责回 ERROR 并关闭
    }
    std::shared_ptr<LinkState> l(new LinkState());
    ++nextLinkId;
    l->id = nextLinkId;
    l->sock = s;
    l->ip = ip;
    l->port = port;
    l->outbound = outbound;
    l->cfgId = cfgId;
    l->connectedMs = mlNowMs();
    l->lastRecvMs = l->connectedMs;
    links[l->id] = l;
    if (out != nullptr) {
        *out = l;
    }
    return true;
}

void MonitorLink::Impl::dropLink(uint32_t linkId, const std::string &why) {
    std::shared_ptr<LinkState> l;
    {
        std::lock_guard<std::mutex> lock(linksMutex);
        std::map<uint32_t, std::shared_ptr<LinkState> >::iterator it = links.find(linkId);
        if (it == links.end()) {
            return;                        // 已摘除（stop 与 reader 竞争）：不重复处理
        }
        l = it->second;
        links.erase(it);
        retired.push_back(l);
    }
    l->closed.store(true);
    mlClose(l->sock);                      // 让阻塞中的 recv 立刻返回
    l->sock = kMlInvalidSock;

    // 出向目标解除占用（看护线程据此安排退避重连）
    noteOutboundDown(linkId);

    const std::string name = l->peerName.empty()
                                 ? (l->cfgId.empty() ? l->ip : l->cfgId)
                                 : l->peerName;
    if (sink != nullptr) {
        sink->onLinkDown(name, l->outbound, why);
    }
    log(0, std::string("链路断开 #") + std::to_string(linkId) + " " +
               (l->outbound ? "out→" : "in←") + l->ip + ":" + std::to_string(l->port) +
               (name.empty() ? std::string() : ("[" + name + "]")) + "（" + why + "；收 " +
               std::to_string(l->recvFrames) + " 帧，发 " + std::to_string(l->sentFrames) +
               " 帧，收表 " + std::to_string(l->tablesIn) + "）");
}

void MonitorLink::Impl::pruneRetired(void) {
    std::vector<std::shared_ptr<LinkState> > done;
    {
        std::lock_guard<std::mutex> lock(linksMutex);
        for (std::size_t i = 0; i < retired.size();) {
            if (retired[i]->finished.load()) {
                done.push_back(retired[i]);
                retired.erase(retired.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }
    for (std::size_t i = 0; i < done.size(); ++i) {
        if (done[i]->th.joinable()) {
            done[i]->th.join();
        }
    }
}

std::shared_ptr<LinkState> MonitorLink::Impl::findLink(uint32_t linkId) const {
    std::lock_guard<std::mutex> lock(linksMutex);
    std::map<uint32_t, std::shared_ptr<LinkState> >::const_iterator it = links.find(linkId);
    return (it == links.end()) ? std::shared_ptr<LinkState>() : it->second;
}

std::vector<std::shared_ptr<LinkState> > MonitorLink::Impl::snapshot(void) const {
    std::lock_guard<std::mutex> lock(linksMutex);
    std::vector<std::shared_ptr<LinkState> > out;
    out.reserve(links.size());
    for (std::map<uint32_t, std::shared_ptr<LinkState> >::const_iterator it = links.begin();
         it != links.end(); ++it) {
        out.push_back(it->second);
    }
    return out;
}

std::size_t MonitorLink::Impl::countLocked(bool readyOnly) const {
    if (!(readyOnly)) {
        return links.size();
    }
    std::size_t n = 0;
    for (std::map<uint32_t, std::shared_ptr<LinkState> >::const_iterator it = links.begin();
         it != links.end(); ++it) {
        if (it->second->helloDone) {
            ++n;
        }
    }
    return n;
}

bool MonitorLink::Impl::hasInboundFrom(const std::string &peerName) const {
    if (peerName.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(linksMutex);
    for (std::map<uint32_t, std::shared_ptr<LinkState> >::const_iterator it = links.begin();
         it != links.end(); ++it) {
        if ((!(it->second->outbound)) && (it->second->helloDone) && (it->second->peerName == peerName)) {
            return true;                   // 对端已经连进来过：出向连接让位（避免重复上报）
        }
    }
    return false;
}

// ===========================================================================
// Impl：收发与报文处理
// ===========================================================================

bool MonitorLink::Impl::sendRaw(const std::shared_ptr<LinkState> &l, const std::string &frame,
                                const char *what) {
    if ((!(l)) || (l->closed.load()) || (l->sock == kMlInvalidSock)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(l->wmut);
    std::size_t sent = 0;
    while (sent < frame.size()) {
        const int n = static_cast<int>(
            ::send(l->sock, frame.data() + sent, static_cast<int>(frame.size() - sent), 0));
        if (n <= 0) {
            // 发送失败：交给 reader 线程收尾（读写两条路径都在等对方关闭）
            log(1, std::string("发送失败（") + (what != nullptr ? what : "?") + "，#" +
                       std::to_string(l->id) + "）：" + mlLastErr());
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    l->sentFrames += 1;
    framesOut.fetch_add(1);
    return true;
}

void MonitorLink::Impl::sendHello(const std::shared_ptr<LinkState> &l) {
    // 初始化报文：复用 HELLO（role=peer_monitor + 本端 hostId），不新造报文类型
    const std::string frame = simapi::wire::encodeHello(simapi::wire::RolePeerMonitor, hostId);
    sendRaw(l, frame, "HELLO");
}

void MonitorLink::Impl::onFrame(const std::shared_ptr<LinkState> &l, uint16_t msgType,
                                const std::string &body) {
    if ((!(l)) || (!(running.load()))) {
        return;                            // 已停止：迟到的帧直接丢弃
    }
    l->recvFrames += 1;
    framesIn.fetch_add(1);

    switch (msgType) {
    case simapi::wire::MsgHello:
        handleHello(l, body);
        break;
    case simapi::wire::MsgHelloAck:
        handleHelloAck(l, body);
        break;
    case simapi::wire::MsgHealthTable:
        if (!(l->helloDone)) {
            sendRaw(l, simapi::wire::encodeError(simapi::wire::ErrHelloRequired,
                                                 "未握手就发 HEALTH_TABLE"),
                    "ERROR");
            dropLink(l->id, "未握手就发 HEALTH_TABLE");
        } else {
            handleTable(l, body);
        }
        break;
    case simapi::wire::MsgPing:
        sendRaw(l, simapi::wire::encodePong(), "PONG");
        break;
    case simapi::wire::MsgPong:
        l->pongs += 1;
        break;
    case simapi::wire::MsgBye: {
        uint32_t reason = 0;
        std::string note;
        simapi::wire::decodeBye(body, reason, note);
        dropLink(l->id, "对端 BYE（reason=" + std::to_string(reason) +
                            (note.empty() ? std::string() : ("，" + note)) + "）");
        break;
    }
    case simapi::wire::MsgError: {
        uint32_t code = 0;
        std::string msg;
        simapi::wire::decodeError(body, code, msg);
        dropLink(l->id, "对端 ERROR（code=" + std::to_string(code) + "）：" + msg);
        break;
    }
    default:
        // 本端口只跑 peer_monitor 一种语义：DISPLAY_BEAT / PEER_TABLE 等属接线错误
        dropLink(l->id, std::string("收到本链路不支持的报文 ") +
                            simapi::wire::msgTypeName(msgType));
        break;
    }
}

void MonitorLink::Impl::handleHello(const std::shared_ptr<LinkState> &l, const std::string &body) {
    uint32_t role = 0;
    uint32_t protoVer = 0;
    std::string name;
    if (!(simapi::wire::decodeHello(body, role, protoVer, name))) {
        sendRaw(l, simapi::wire::encodeError(simapi::wire::ErrBadFrame, "HELLO 解码失败"), "ERROR");
        dropLink(l->id, "HELLO 解码失败");
        return;
    }
    if (l->outbound) {
        // 我们发起的连接不该由对方发 HELLO（说明对端把我们也当成客户端：接线/配置错）
        sendRaw(l, simapi::wire::encodeError(simapi::wire::ErrBadRole, "出向链路不接收 HELLO"),
                "ERROR");
        dropLink(l->id, "出向链路收到 HELLO（对端也把自己当客户端？）");
        return;
    }
    if (role != simapi::wire::RolePeerMonitor) {
        sendRaw(l, simapi::wire::encodeError(
                       simapi::wire::ErrBadRole,
                       std::string("本端口只接收 peer_monitor 角色（收到 ") +
                           simapi::wire::roleName(role) + "），显控/对端热备请连 net.bridge 端口"),
                "ERROR");
        dropLink(l->id, std::string("角色不支持：") + simapi::wire::roleName(role));
        return;
    }
    if (protoVer != simapi::wire::kVersion) {
        sendRaw(l, simapi::wire::encodeError(simapi::wire::ErrBadRole,
                                             "线格式版本不支持：" + std::to_string(protoVer)),
                "ERROR");
        dropLink(l->id, "线格式版本不支持：" + std::to_string(protoVer));
        return;
    }
    l->peerName = name;
    l->helloDone = true;
    ++sessionSeq;
    sendRaw(l, simapi::wire::encodeHelloAck(simapi::wire::AckOk, sessionSeq, "ok:" + hostId),
            "HELLO_ACK");
    log(0, "入向链路握手成功 #" + std::to_string(l->id) + " " + l->ip + ":" +
               std::to_string(l->port) + "[" + name + "]（对端主动连入）");
    // 同一对端只保留一条链路：对端已主动连进来，就把我们那条出向让掉（避免重复上报）
    yieldOutboundTo(name);
    if (sink != nullptr) {
        sink->onLinkUp(name, false);
    }
}

void MonitorLink::Impl::handleHelloAck(const std::shared_ptr<LinkState> &l,
                                       const std::string &body) {
    uint32_t code = 0;
    uint32_t sessionId = 0;
    std::string info;
    if (!(simapi::wire::decodeHelloAck(body, code, sessionId, info))) {
        dropLink(l->id, "HELLO_ACK 解码失败");
        return;
    }
    if (!(l->outbound)) {
        dropLink(l->id, "入向链路收到 HELLO_ACK（对端是客户端？）");
        return;
    }
    if (code != simapi::wire::AckOk) {
        dropLink(l->id, "对端拒绝建链（code=" + std::to_string(code) + "）：" + info);
        return;
    }

    // info 约定为 "ok:<对端 hostId>"（net.bridge 的同一约定），去掉前缀得到对端名
    std::string name = info;
    if ((name.size() > 3) && (name.compare(0, 3, "ok:") == 0)) {
        name = name.substr(3);
    }
    if (name.empty()) {
        name = l->cfgId.empty() ? l->ip : l->cfgId;
    }
    l->peerName = name;

    // 防重复建链：对端已经主动连进来过 → 出向主动让位（同一对端只保留一条链路）。
    // 注意不是“永不重连”：让位只把退避放大（见 noteOutboundDown），
    // 对方那条链路一旦消失，本端仍会按退避自动恢复。
    if (hasInboundFrom(l->peerName)) {
        for (std::size_t i = 0; i < targets.size(); ++i) {
            if (targets[i]->linkId == l->id) {
                targets[i]->yields += 1;
            }
        }
        sendRaw(l, simapi::wire::encodeBye(0, "duplicate link: inbound exists"), "BYE");
        dropLink(l->id, "对端已有入向链路，出向让位（防重复上报）");
        return;
    }

    l->helloDone = true;
    log(0, "出向链路握手成功 #" + std::to_string(l->id) + " → " + l->ip + ":" +
               std::to_string(l->port) + "[" + name + "]（本端主动连出）");
    if (sink != nullptr) {
        sink->onLinkUp(name, true);
    }
}

void MonitorLink::Impl::handleTable(const std::shared_ptr<LinkState> &l, const std::string &body) {
    simapi::wire::Table wireTable;
    if (!(simapi::wire::decodeTable(body, wireTable))) {
        sendRaw(l, simapi::wire::encodeError(simapi::wire::ErrBadFrame, "HEALTH_TABLE 解码失败"),
                "ERROR");
        dropLink(l->id, "HEALTH_TABLE 解码失败");
        return;
    }
    simapi::PluginHealthTable table = simapi::wire::fromWire(wireTable);
    if (table.fromHostId.empty()) {
        table.fromHostId = l->peerName;    // 对端没填 fromHostId：用链路身份兜底
    }
    l->tablesIn += 1;
    tablesIn.fetch_add(1);
    if (sink != nullptr) {
        // 注入 simfw/peer_health_table（与 net.bridge 收到对端整表后完全同一条路）
        sink->onLinkTable(table.fromHostId, table);
    }
}

// ===========================================================================
// Impl：accept 线程 + reader 线程
// ===========================================================================

void MonitorLink::Impl::acceptLoop(void) {
    while (!(stopReq.load())) {
        sockaddr_storage ss;
        (void)std::memset(&ss, 0, sizeof(ss));
        ml_socklen_t len = static_cast<ml_socklen_t>(sizeof(ss));
        const ml_socket_t s = ::accept(listenSock, reinterpret_cast<sockaddr *>(&ss), &len);
        if (s == kMlInvalidSock) {
            if (stopReq.load()) {
                break;                     // stop() 关了监听：正常退出
            }
            const int code = mlSockErr();
            if (mlIsRetryable(code)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            log(1, "accept 失败：" + mlLastErr());
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // 反查对端地址（日志用）
        std::string peerIp = "?";
        int peerPort = 0;
        {
            char host[NI_MAXHOST] = {0};
            char serv[NI_MAXSERV] = {0};
            if (::getnameinfo(reinterpret_cast<sockaddr *>(&ss), len, host, sizeof(host), serv,
                              sizeof(serv), (NI_NUMERICHOST) | (NI_NUMERICSERV)) == 0) {
                peerIp = host;
                peerPort = std::atoi(serv);
            }
        }
        mlSetNoDelay(s);

        std::shared_ptr<LinkState> l;
        if (!(adoptSocket(s, peerIp, peerPort, false, std::string(), &l))) {
            // 连接数上限：回一帧 ERROR 再关（绝不挤掉已有连接）
            const std::string frame = simapi::wire::encodeError(
                simapi::wire::ErrTooManyClients,
                "monitor link busy: maxLinks=" + std::to_string(cfg.maxLinks) + " reached");
            std::size_t sent = 0;
            while (sent < frame.size()) {
                const int n = static_cast<int>(
                    ::send(s, frame.data() + sent, static_cast<int>(frame.size() - sent), 0));
                if (n <= 0) {
                    break;
                }
                sent += static_cast<std::size_t>(n);
            }
            log(1, "拒绝连接（已达上限 " + std::to_string(cfg.maxLinks) + "）：" + peerIp + ":" +
                       std::to_string(peerPort));
            mlClose(s);
            continue;
        }

        log(0, "新入向连接 #" + std::to_string(l->id) + " 来自 " + peerIp + ":" +
                   std::to_string(peerPort) + "，等待 HELLO（" +
                   std::to_string(cfg.helloTimeoutMs) + "ms 内）");
        l->th = std::thread(&MonitorLink::Impl::readerLoop, this, l);
    }
}

void MonitorLink::Impl::readerLoop(std::shared_ptr<LinkState> l) {
    simapi::wire::FrameStream stream;
    std::vector<std::pair<uint16_t, std::string> > frames;
    std::vector<char> buf(kMlRecvChunk);
    std::string why = "对端关闭连接";

    while ((!(stopReq.load())) && (!(l->closed.load()))) {
        const int n =
            static_cast<int>(::recv(l->sock, buf.data(), static_cast<int>(buf.size()), 0));
        if (n == 0) {
            why = "对端关闭连接";
            break;
        }
        if (n < 0) {
            if ((stopReq.load()) || (l->closed.load())) {
                why = "本地关闭";
                break;
            }
            why = "recv 失败：" + mlLastErr();
            break;
        }
        l->lastRecvMs = mlNowMs();

        frames.clear();
        std::string err;
        if (!(stream.feed(buf.data(), static_cast<std::size_t>(n), frames, err))) {
            sendRaw(l, simapi::wire::encodeError(simapi::wire::ErrBadFrame, err), "ERROR");
            why = "协议错：" + err;
            break;
        }
        for (std::size_t i = 0; i < frames.size(); ++i) {
            onFrame(l, frames[i].first, frames[i].second);
            if (l->closed.load()) {
                why = "本地关闭";
                break;                     // onFrame 里可能已摘除本链路
            }
        }
    }

    dropLink(l->id, why);
    l->finished.store(true);               // 看护线程据此 join 并回收
}

// ===========================================================================
// Impl：看护线程（保活 / 超时 / 出向重连）
// ===========================================================================

void MonitorLink::Impl::guardLoop(void) {
    const int sliceMs = 50;
    const int pingMs = cfg.pingIntervalMs > 0 ? cfg.pingIntervalMs : 1000;
    const int slices = (pingMs + sliceMs - 1) / sliceMs;

    while (!(stopReq.load())) {
        // 分片睡眠：stop 时最多等 50ms 就能退出，不必等满一个 PING 周期
        for (int i = 0; (i < slices) && (!(stopReq.load())); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(sliceMs));
        }
        if (stopReq.load()) {
            break;
        }
        const uint64_t now = mlNowMs();

        // ---- ① 保活 + 握手/空闲超时 ----
        const std::vector<std::shared_ptr<LinkState> > snap = snapshot();
        for (std::size_t i = 0; i < snap.size(); ++i) {
            const LinkState &l = *snap[i];
            if (!(l.helloDone)) {
                if (now >= l.connectedMs + static_cast<uint64_t>(cfg.helloTimeoutMs)) {
                    log(1, "握手超时 #" + std::to_string(l.id) + "（" + l.ip + ":" +
                               std::to_string(l.port) + "，" +
                               std::to_string(cfg.helloTimeoutMs) + "ms 内未完成 HELLO 交互）");
                    dropLink(l.id, "握手超时");
                }
                continue;                  // 未握手：不发 PING
            }
            if (now >= l.lastRecvMs + static_cast<uint64_t>(cfg.idleTimeoutMs)) {
                log(1, "空闲超时 #" + std::to_string(l.id) + " " + l.peerName + "（" +
                           std::to_string(cfg.idleTimeoutMs) + "ms 未收到任何帧）");
                dropLink(l.id, "空闲超时");
                continue;
            }
            sendRaw(snap[i], simapi::wire::encodePing(), "PING");
        }

        // ---- ② 出向：断线重连（指数退避，封顶 maxBackoffMs） ----
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const std::shared_ptr<OutTargetState> &t = targets[i];
            if (t->linkId != 0) {
                std::shared_ptr<LinkState> live = findLink(t->linkId);
                if ((live) && (!(live->closed.load()))) {
                    continue;              // 链路还活着
                }
                t->linkId = 0;
            }
            if (now < t->nextTryMs) {
                continue;                  // 还在退避窗口内
            }
            reconnects.fetch_add(1);
            std::string err;
            if (connectOne(t, &err)) {
                t->backoffMs = 0;          // 成功：退避清零
            } else {
                const int base = cfg.reconnectMs > 0 ? cfg.reconnectMs : 2000;
                const int cap = cfg.maxBackoffMs > base ? cfg.maxBackoffMs : base;
                t->backoffMs = (t->backoffMs <= 0) ? base : std::min(t->backoffMs * 2, cap);
                t->nextTryMs = mlNowMs() + static_cast<uint64_t>(t->backoffMs);
                log(1, "主动连 " + t->cfg.host + ":" + std::to_string(t->cfg.port) + " 失败（" +
                           err + "），" + std::to_string(t->backoffMs) + "ms 后重试");
            }
        }

        // ---- ③ 回收已结束的 reader 线程（长跑不漏线程句柄） ----
        pruneRetired();
    }
}

// ===========================================================================
// Impl：出向连接
// ===========================================================================

bool MonitorLink::Impl::connectOne(const std::shared_ptr<OutTargetState> &t, std::string *err) {
    char portText[16];
    (void)std::snprintf(portText, sizeof(portText), "%d", t->cfg.port);

    addrinfo hints;
    (void)std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo *res = nullptr;
    const int gai = ::getaddrinfo(t->cfg.host.c_str(), portText, &hints, &res);
    if (gai != 0) {
        if (err) {
            *err = "地址解析失败（" + t->cfg.host + "）：返回值 " + std::to_string(gai);
        }
        return false;
    }

    ml_socket_t s = kMlInvalidSock;
    std::string peerIp = t->cfg.host;
    std::string lastErr;
    for (addrinfo *it = res; it != nullptr; it = it->ai_next) {
        ml_socket_t cand = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (cand == kMlInvalidSock) {
            lastErr = mlLastErr();
            continue;
        }

        // 非阻塞 connect + select 超时：默认阻塞 connect 在对端不可达时要等几十秒，
        // 会把看护线程卡住（PING/超时判定一起停摆）。
        mlSetNonBlocking(cand, true);
        const int rc = ::connect(cand, it->ai_addr, static_cast<ml_socklen_t>(it->ai_addrlen));
        if (rc != 0) {
            const int code = mlSockErr();
            if (!(mlIsInProgress(code))) {
                lastErr = "connect 失败：" + mlLastErr();
                mlClose(cand);
                continue;
            }
            fd_set wset;
            FD_ZERO(&wset);
            FD_SET(cand, &wset);
            timeval tv;
            tv.tv_sec = static_cast<long>(cfg.connectTimeoutMs / 1000);
            tv.tv_usec = static_cast<long>((cfg.connectTimeoutMs % 1000) * 1000);
            const int sel = ::select(static_cast<int>(cand) + 1, nullptr, &wset, nullptr, &tv);
            if (sel <= 0) {
                lastErr = (sel == 0) ? ("连接超时（" + std::to_string(cfg.connectTimeoutMs) + "ms）")
                                     : ("select 失败：" + mlLastErr());
                mlClose(cand);
                continue;
            }
            int soErr = 0;
            ml_socklen_t soLen = static_cast<ml_socklen_t>(sizeof(soErr));
            if ((::getsockopt(cand, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soErr), &soLen) !=
                    0) || (soErr != 0)) {
                lastErr = "connect 未完成：错误码 " + std::to_string(soErr);
                mlClose(cand);
                continue;
            }
        }
        mlSetNonBlocking(cand, false);
        s = cand;
        break;
    }
    ::freeaddrinfo(res);

    if (s == kMlInvalidSock) {
        if (err) {
            *err = lastErr.empty() ? std::string("无法建立连接") : lastErr;
        }
        return false;
    }

    mlSetNoDelay(s);
    {
        // 反查对端 IP（日志/诊断用）
        sockaddr_storage ss;
        (void)std::memset(&ss, 0, sizeof(ss));
        ml_socklen_t len = static_cast<ml_socklen_t>(sizeof(ss));
        char host[NI_MAXHOST] = {0};
        char serv[NI_MAXSERV] = {0};
        if ((::getpeername(s, reinterpret_cast<sockaddr *>(&ss), &len) == 0) && (::getnameinfo(reinterpret_cast<sockaddr *>(&ss), len, host, sizeof(host), serv,
                          sizeof(serv), (NI_NUMERICHOST) | (NI_NUMERICSERV)) == 0)) {
            peerIp = host;
        }
    }

    std::shared_ptr<LinkState> l;
    if (!(adoptSocket(s, peerIp, t->cfg.port, true, t->cfg.id, &l))) {
        if (err) {
            *err = "已达连接数上限 " + std::to_string(cfg.maxLinks);
        }
        mlClose(s);
        return false;
    }
    t->linkId = l->id;
    log(0, "出向已建连 #" + std::to_string(l->id) + " → " + peerIp + ":" +
               std::to_string(l->port) + "，发送 HELLO(name=" + hostId + ")");
    l->th = std::thread(&MonitorLink::Impl::readerLoop, this, l);
    sendHello(l);                          // 初始化报文：带 id 建链
    return true;
}

void MonitorLink::Impl::noteOutboundDown(uint32_t linkId) {
    for (std::size_t i = 0; i < targets.size(); ++i) {
        if (targets[i]->linkId != linkId) {
            continue;
        }
        targets[i]->linkId = 0;
        const int base = cfg.reconnectMs > 0 ? cfg.reconnectMs : 2000;
        const int cap = cfg.maxBackoffMs > base ? cfg.maxBackoffMs : base;
        int wait = (targets[i]->backoffMs <= 0) ? base : std::min(targets[i]->backoffMs * 2, cap);
        int backoff = wait;
        if (targets[i]->yields > 0) {
            // 让位（对端已有另一条链路）：退避放大到 cap×(1<<yields)，最长 5 分钟。
            // 这样"对端一直主动连进来"时本端不会频繁反复建链；对端那条链路消失后自动恢复。
            const int step = std::min(targets[i]->yields, 4);
            backoff = std::min(cap * (1 << step), 300000);
        }
        targets[i]->backoffMs = backoff;
        targets[i]->nextTryMs = mlNowMs() + static_cast<uint64_t>(backoff);
        return;
    }
}

void MonitorLink::Impl::yieldOutboundTo(const std::string &peerName) {
    if (peerName.empty()) {
        return;
    }
    const std::vector<std::shared_ptr<LinkState> > snap = snapshot();
    for (std::size_t i = 0; i < snap.size(); ++i) {
        if ((!(snap[i]->outbound)) || (snap[i]->peerName != peerName)) {
            continue;
        }
        // 只让位“已握手且对端名相同”的出向链路，避免误伤正在握手中的连接
        if (!(snap[i]->helloDone)) {
            continue;
        }
        for (std::size_t k = 0; k < targets.size(); ++k) {
            if (targets[k]->linkId == snap[i]->id) {
                targets[k]->yields += 1;
            }
        }
        sendRaw(snap[i], simapi::wire::encodeBye(0, "yield: inbound link exists"), "BYE");
        log(0, "对端 " + peerName + " 已主动连入，出向链路 #" + std::to_string(snap[i]->id) +
                   " 让位（同一对端只保留一条链路）");
        dropLink(snap[i]->id, "对端已主动连入，出向让位（防重复上报）");
    }
}

}  // namespace monitor










