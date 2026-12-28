/**
 * @file WireServer.cpp
 * @brief 桥的 TCP 服务端实现（见 WireServer.h 的线程模型说明）。
 */

#include "WireServer.h"   // 必须最先包含：winsock2.h 要在 windows.h 之前

#include "WireProtocol.h"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace netbridge {

uint64_t steadyNowMs(void) {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool setTcpNoDelay(wire_socket_t sock) {
    int one = 1;
    return ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY,
                        reinterpret_cast<const char *>(&one), sizeof(one)) == 0;
}

void closeSocketGracefully(wire_socket_t sock) {
    if (sock == kWireInvalidSocket) {
        return;
    }
#if defined(_WIN32)
    ::shutdown(sock, SD_BOTH);
    (void)::closesocket(sock);
#else
    ::shutdown(sock, SHUT_RDWR);
    ::close(sock);
#endif
}

#if defined(_WIN32)
typedef int wire_socklen_t;
#else
typedef socklen_t wire_socklen_t;
#endif

#if defined(_WIN32)
namespace {

std::mutex g_wsaMutex;      ///< 保护下面的引用计数
int g_wsaRefs = 0;          ///< WSAStartup 引用计数

/** @brief 首次调用做 WSAStartup；返回是否可用。 */
bool wsaAcquire(std::string *err) {
    std::lock_guard<std::mutex> lock(g_wsaMutex);
    if (g_wsaRefs > 0) {
        ++g_wsaRefs;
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
    g_wsaRefs = 1;
    return true;
}

/** @brief 释放一次引用；减到 0 时 WSACleanup。 */
void wsaRelease(void) {
    std::lock_guard<std::mutex> lock(g_wsaMutex);
    if (g_wsaRefs > 0) {
        --g_wsaRefs;
        if (g_wsaRefs == 0) {
            (void)::WSACleanup();
        }
    }
}

/** @brief 最近一次 socket 错误的可读描述。 */
std::string lastSocketError(void) {
    return "错误码 " + std::to_string(::WSAGetLastError());
}

/** @brief 取当前 socket 错误码。 */
int socketErrCode(void) { return ::WSAGetLastError(); }

/** @brief 该错误是否属于"可重试"（accept 被打断等）。 */
bool isRetryable(int code) {
    return (code == WSAEINTR) || (code == WSAEWOULDBLOCK) || (code == WSAECONNABORTED);
}

}  // namespace
#else
#include <cerrno>

namespace {

bool wsaAcquire(std::string *) { return true; }
void wsaRelease(void) {}
std::string lastSocketError(void) { return "errno " + std::to_string(errno); }
int socketErrCode(void) { return errno; }
bool isRetryable(int code) { return code == EINTR || code == EAGAIN || code == EWOULDBLOCK; }

}  // namespace
#endif

using wire::FrameStream;
using wire::MsgError;

namespace {

/** @brief 回读实际绑定的端口（配置传 0 时由系统分配，日志里要打真实值）。 */
int readBoundPort(wire_socket_t sock) {
    if (sock == kWireInvalidSocket) {
        return 0;
    }
    sockaddr_storage ss;
    (void)std::memset(&ss, 0, sizeof(ss));
    wire_socklen_t len = static_cast<wire_socklen_t>(sizeof(ss));
    if (::getsockname(sock, reinterpret_cast<sockaddr *>(&ss), &len) != 0) {
        return 0;
    }
    if (ss.ss_family == AF_INET) {
        return static_cast<int>(ntohs(reinterpret_cast<sockaddr_in *>(&ss)->sin_port));
    }
    if (ss.ss_family == AF_INET6) {
        return static_cast<int>(ntohs(reinterpret_cast<sockaddr_in6 *>(&ss)->sin6_port));
    }
    return 0;
}

/** @brief 收帧缓冲大小：一次 recv 的上限（不影响单帧最大 1 MiB，FrameStream 会拼接）。 */
const std::size_t kRecvChunk = 8192;

}  // namespace

// ---------------------------------------------------------------------------
// 构造 / 析构
// ---------------------------------------------------------------------------

WireServer::WireServer(void)
    : running_(false), stopRequested_(false), nextClientId_(0) {}

WireServer::~WireServer(void) { stop(); }

// ---------------------------------------------------------------------------
// start / stop
// ---------------------------------------------------------------------------

bool WireServer::start(const std::string &host, int port, int maxClients, WireServerSink *sink,
                       std::string *err) {
    if (running_.load()) {
        if (err) {
            *err = "WireServer 已在运行";
        }
        return false;
    }
    if (!(sink)) {
        if (err) {
            *err = "WireServer::start 的 sink 为空";
        }
        return false;
    }
    if ((port < 0) || (port > 65535)) {
        if (err) {
            *err = "端口越界：" + std::to_string(port);
        }
        return false;
    }
    if (!(wsaAcquire(err))) {
        return false;
    }

    sink_ = sink;
    maxClients_ = maxClients > 0 ? maxClients : 8;

    char portText[16];
    (void)std::snprintf(portText, sizeof(portText), "%d", port);

    addrinfo hints;
    (void)std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;      // 主机为空 → 监听全部网卡

    addrinfo *res = nullptr;
    const char *hostArg = host.empty() ? nullptr : host.c_str();
    const int gai = ::getaddrinfo(hostArg, portText, &hints, &res);
    if (gai != 0) {
        if (err) {
            *err = "getaddrinfo 失败（host=" + host + ", port=" + portText + "），返回值 " +
                   std::to_string(gai);
        }
        wsaRelease();
        return false;
    }

    wire_socket_t bound = kWireInvalidSocket;
    std::string lastErr;
    for (addrinfo *it = res; it != nullptr; it = it->ai_next) {
        wire_socket_t s = ::socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (s == kWireInvalidSocket) {
            lastErr = lastSocketError();
            continue;
        }
#if defined(_WIN32)
        {
            // 独占绑定：避免两个实例绑同一端口时"看起来都成功"
            BOOL exclusive = TRUE;
            ::setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                         reinterpret_cast<const char *>(&exclusive), sizeof(exclusive));
        }
#endif
        if (::bind(s, it->ai_addr, static_cast<wire_socklen_t>(it->ai_addrlen)) != 0) {
            lastErr = "bind 失败：" + lastSocketError();
            closeSocketGracefully(s);
            continue;
        }
        if (::listen(s, SOMAXCONN) != 0) {
            lastErr = "listen 失败：" + lastSocketError();
            closeSocketGracefully(s);
            continue;
        }
        bound = s;
        break;
    }
    ::freeaddrinfo(res);

    if (bound == kWireInvalidSocket) {
        if (err) {
            *err = "无法监听 " + host + ":" + portText +
                   (lastErr.empty() ? std::string() : ("（" + lastErr + "）"));
        }
        wsaRelease();
        return false;
    }
    listenSock_ = bound;
    boundPort_ = readBoundPort(bound);
    stopRequested_.store(false);
    running_.store(true);
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        clients_.clear();
        retired_.clear();
    }
    acceptThread_ = std::thread(&WireServer::acceptLoop, this);

    if (err) {
        err->clear();
    }
    return true;
}

void WireServer::stop(void) {
    const bool hadListen = (listenSock_ != kWireInvalidSocket);
    bool hadClients = false;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        hadClients = (!(clients_.empty())) || (!(retired_.empty()));
    }
    if ((!(running_.load())) && (!(hadListen)) && (!(hadClients)) && (!(acceptThread_.joinable()))) {
        return;                     // 从未启动 或 已经彻底停过：幂等返回
    }

    stopRequested_.store(true);

    // ① 关监听套接字：让阻塞中的 accept() 立刻返回
    const wire_socket_t ls = listenSock_;
    listenSock_ = kWireInvalidSocket;
    if (ls != kWireInvalidSocket) {
        closeSocketGracefully(ls);
    }

    // ② 关所有在册连接：让阻塞中的 recv() 返回，并全部转入待 join 列表
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        for (std::map<uint32_t, std::shared_ptr<Client> >::iterator it = clients_.begin();
             it != clients_.end(); ++it) {
            it->second->closed.store(true);
            closeSocketGracefully(it->second->sock);
            it->second->sock = kWireInvalidSocket;
            retired_.push_back(it->second);
        }
        clients_.clear();
    }

    // ③ join accept 线程
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }

    // ④ join 全部 reader 线程（此后 sink_ 才置空：回调不会再发生）
    std::vector<std::shared_ptr<Client> > pending;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        pending.swap(retired_);
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
        if (pending[i]->th.joinable()) {
            pending[i]->th.join();
        }
    }

    sink_ = nullptr;
    running_.store(false);
    boundPort_ = 0;
    wsaRelease();
}

// ---------------------------------------------------------------------------
// 连接与收帧
// ---------------------------------------------------------------------------

void WireServer::readerLoop(std::shared_ptr<Client> c) {
    FrameStream stream;
    std::vector<std::pair<uint16_t, std::string> > frames;
    std::string why = "对端关闭";
    std::vector<char> buf(kRecvChunk);

    while ((!(stopRequested_.load())) && (!(c->closed.load()))) {
        const int n = static_cast<int>(
            ::recv(c->sock, buf.data(), static_cast<int>(buf.size()), 0));
        if (n == 0) {
            why = "对端关闭连接";
            break;
        }
        if (n < 0) {
            if ((stopRequested_.load()) || (c->closed.load())) {
                why = "本地关闭";
                break;
            }
            why = "recv 失败：" + lastSocketError();
            break;
        }
        c->lastRecvMs.store(steadyNowMs());

        frames.clear();
        std::string err;
        if (!(stream.feed(buf.data(), static_cast<std::size_t>(n), frames, err))) {
            // 协议错：回一帧 ERROR 让对端知道原因，然后断开（不信任这条流）
            (void)send(c->id, wire::encodeError(wire::ErrBadFrame, err));
            why = "协议错：" + err;
            break;
        }
        for (std::size_t i = 0; i < frames.size(); ++i) {
            if (sink_) {
                sink_->onWireFrame(c->id, frames[i].first, frames[i].second);
            }
        }
    }

    dropClient(c->id, why);
    c->finished.store(true);   // 最后一行：此后本线程可被安全 join
}

void WireServer::dropClient(uint32_t clientId, const std::string &why) {
    std::shared_ptr<Client> c;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        std::map<uint32_t, std::shared_ptr<Client> >::iterator it = clients_.find(clientId);
        if (it == clients_.end()) {
            return;                        // 已经摘除（stop() 或 closeClient 先做的）
        }
        c = it->second;
        clients_.erase(it);
        retired_.push_back(c);             // 线程对象仍归 retired_，等 stop()/prune 统一 join
    }
    c->closed.store(true);
    closeSocketGracefully(c->sock);
    c->sock = kWireInvalidSocket;
    if (sink_) {
        sink_->onWireDisconnected(clientId, why);
    }
}

void WireServer::pruneRetired(void) {
    std::vector<std::shared_ptr<Client> > done;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        for (std::size_t i = 0; i < retired_.size();) {
            if (retired_[i]->finished.load()) {
                done.push_back(retired_[i]);
                retired_.erase(retired_.begin() + static_cast<std::ptrdiff_t>(i));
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

// ---------------------------------------------------------------------------
// 发送 / 查询
// ---------------------------------------------------------------------------

bool WireServer::send(uint32_t clientId, const std::string &frame) {
    std::shared_ptr<Client> c;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        std::map<uint32_t, std::shared_ptr<Client> >::iterator it = clients_.find(clientId);
        if (it == clients_.end()) {
            return false;
        }
        c = it->second;
    }
    if ((c->closed.load()) || (c->sock == kWireInvalidSocket)) {
        return false;
    }
    std::lock_guard<std::mutex> wlock(c->wmutex);
    std::size_t sent = 0;
    while (sent < frame.size()) {
        const int n = static_cast<int>(
            ::send(c->sock, frame.data() + sent, static_cast<int>(frame.size() - sent), 0));
        if (n <= 0) {
            return false;      // 写失败：让 reader 线程在下一轮 recv 里发现并收尾
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

std::vector<uint32_t> WireServer::clientIds(void) const {
    std::lock_guard<std::mutex> lock(clientsMutex_);
    std::vector<uint32_t> out;
    out.reserve(clients_.size());
    for (std::map<uint32_t, std::shared_ptr<Client> >::const_iterator it = clients_.begin();
         it != clients_.end(); ++it) {
        out.push_back(it->first);
    }
    return out;
}

std::size_t WireServer::clientCount(void) const {
    std::lock_guard<std::mutex> lock(clientsMutex_);
    return clients_.size();
}

void WireServer::closeClient(uint32_t clientId, const std::string &why) {
    dropClient(clientId, why);
}

// ---------------------------------------------------------------------------
// accept 线程：接新连接、上限保护、派发 reader 线程
// ---------------------------------------------------------------------------

void WireServer::acceptLoop(void) {
    while (!(stopRequested_.load())) {
        sockaddr_storage ss;
        (void)std::memset(&ss, 0, sizeof(ss));
        wire_socklen_t len = static_cast<wire_socklen_t>(sizeof(ss));
        const wire_socket_t s =
            ::accept(listenSock_, reinterpret_cast<sockaddr *>(&ss), &len);
        if (s == kWireInvalidSocket) {
            if (stopRequested_.load()) {
                break;                        // stop() 关了监听：正常退出
            }
            const int code = socketErrCode();
            if (isRetryable(code)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (sink_) {
                sink_->onWireLog(1, "accept 失败：" + lastSocketError());
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // 从 socket 反查对端地址（日志用）
        std::string peerIp = "?";
        int peerPort = 0;
        {
            wire_socklen_t plen = static_cast<wire_socklen_t>(sizeof(ss));
            char host[NI_MAXHOST] = {0};
            char serv[NI_MAXSERV] = {0};
            if (::getnameinfo(reinterpret_cast<sockaddr *>(&ss), plen, host, sizeof(host), serv,
                              sizeof(serv), (NI_NUMERICHOST) | (NI_NUMERICSERV)) == 0) {
                peerIp = host;
                peerPort = std::atoi(serv);
            }
        }
        setTcpNoDelay(s);

        // 连接数上限：超了直接回 ERROR 并断开，绝不挤掉已有连接
        if (clientCount() >= static_cast<std::size_t>(maxClients_)) {
            const std::string frame = wire::encodeError(
                wire::ErrTooManyClients,
                "bridge busy: maxClients=" + std::to_string(maxClients_) + " reached");
            std::size_t sent = 0;
            while (sent < frame.size()) {
                const int n = static_cast<int>(
                    ::send(s, frame.data() + sent, static_cast<int>(frame.size() - sent), 0));
                if (n <= 0) {
                    break;
                }
                sent += static_cast<std::size_t>(n);
            }
            if (sink_) {
                sink_->onWireLog(1, "拒绝连接（已达上限 " + std::to_string(maxClients_) + "）：" +
                                        peerIp + ":" + std::to_string(peerPort));
            }
            closeSocketGracefully(s);
            continue;
        }

        std::shared_ptr<Client> c(new Client());
        ++nextClientId_;
        c->id = nextClientId_;
        c->sock = s;
        c->ip = peerIp;
        c->port = peerPort;
        c->lastRecvMs.store(steadyNowMs());
        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            clients_[c->id] = c;
        }
        pruneRetired();
        c->th = std::thread(&WireServer::readerLoop, this, c);   // 线程对象存在 Client 里，stop() 统一 join

        if (sink_) {
            sink_->onWireConnected(c->id, peerIp, peerPort);
        }
    }
}

}  // namespace netbridge
