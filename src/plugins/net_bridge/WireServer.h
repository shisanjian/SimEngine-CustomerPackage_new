#pragma once

/**
 * @file WireServer.h
 * @brief 桥的 TCP 服务端：监听 / 连接管理 / 收发定长帧（winsock2；POSIX 兼容写法）。
 *
 * 线程模型（为什么不用 ctx.threadPool()）：
 *   线程池是**固定大小**（≈CPU 核数），而 socket 的 accept/recv 是**阻塞**的。
 *   把长驻阻塞调用塞进公共池会把工人占满，导致其它插件（如健康表落盘的 1s 任务）
 *   拿不到工人。因此这里用**自有 std::thread**：
 *       1 个 accept 线程  +  每个客户端 1 个 reader 线程
 *   全部线程在 stop() 里 join，保证插件卸载时干净收尾。
 *
 * 线程安全：send()/broadcast()/clientIds() 可从任意线程调用（内部加锁）；
 *           sink 回调在 accept/reader 线程上触发，实现方自己保证线程安全。
 *
 * 协议无关：本类只搬字节；粘包/半包交给 wire::FrameStream，分角色交给插件。
 *
 * 头文件包含顺序要求：winsock2.h 必须在 windows.h 之前，故本头文件只包含
 * 网络相关头，插件 .cpp 里应**第一个**包含它。
 */

#if !defined(_WIN32)
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#endif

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
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace netbridge {

#if defined(_WIN32)
/** @brief 套接字类型（Windows 是 SOCKET，POSIX 是 int）。 */
typedef SOCKET wire_socket_t;
/** @brief 非法套接字值。 */
const wire_socket_t kWireInvalidSocket = INVALID_SOCKET;
#else
typedef int wire_socket_t;
const wire_socket_t kWireInvalidSocket = -1;
#endif

/** @brief 桥的网络事件回调（由插件实现）。 */
class WireServerSink {
public:
    virtual ~WireServerSink(void) {}

    /** @brief 新连接建立（此时尚未握手）。 */
    virtual void onWireConnected(uint32_t clientId, const std::string &peerIp, int peerPort) = 0;
    /** @brief 收到一帧完整报文。 */
    virtual void onWireFrame(uint32_t clientId, uint16_t msgType, const std::string &body) = 0;
    /** @brief 连接断开（why 说明原因，用于日志）。 */
    virtual void onWireDisconnected(uint32_t clientId, const std::string &why) = 0;
    /** @brief 日志：level 0=info 1=warn 2=error。 */
    virtual void onWireLog(int level, const std::string &message) = 0;
};

/**
 * @brief TCP 服务端：单端口、多客户端、定长帧收发。
 *
 * 生命周期：start() → …send()… → stop()（可反复 start/stop，stop 幂等）。
 */
class WireServer {
public:
    /** @brief 构造：不监听。 */
    WireServer(void);
    /** @brief 析构：若仍在运行则先 stop()。 */
    ~WireServer(void);

    WireServer(const WireServer &) = delete;
    WireServer &operator=(const WireServer &) = delete;

    /**
     * @brief 开始监听。
     * @param host       监听地址（"0.0.0.0"=全部网卡，"127.0.0.1"=仅本机）
     * @param port       监听端口
     * @param maxClients 同时在册客户端上限（超过的直接拒并断开）
     * @param sink       事件回调（须在其生命周期内有效）
     * @param err        失败原因
     */
    bool start(const std::string &host, int port, int maxClients, WireServerSink *sink,
               std::string *err);

    /**
     * @brief 停止：关监听 + 关所有连接 + join 全部自有线程。幂等。
     *
     * @note 收场路径**不回调** onWireDisconnected：插件正在拆除，实现方应在 stop()
     *       之后自行清空连接侧状态（桥就是把 peers_ 整表丢掉并打一条汇总日志）。
     */
    void stop(void);

    /** @brief 是否正在监听。 */
    bool running(void) const { return running_.load(); }

    /** @brief 实际监听端口（端口传 0 时由系统分配，这里可回读）。 */
    int boundPort(void) const { return boundPort_; }

    /** @brief 向指定客户端发一帧；返回是否全部写出。 */
    bool send(uint32_t clientId, const std::string &frame);

    /** @brief 在册客户端 id 快照。 */
    std::vector<uint32_t> clientIds(void) const;

    /** @brief 在册客户端数量。 */
    std::size_t clientCount(void) const;

    /** @brief 主动断开指定客户端（握手失败/协议错时用）。 */
    void closeClient(uint32_t clientId, const std::string &why);

    /**
     * @brief 回收已结束的 reader 线程（join 并从待回收表移除）。
     *
     * 每次新连接进来会顺带回收一次；长时间只有"连接-断开"循环而无新连接的场景
     * （例如对端反复重连一次只留一个客户端）建议由调用方定期调用（桥的 ping 线程每拍调用）。
     */
    void pruneRetired(void);

private:
    /** @brief 单个连接。shared_ptr 让 reader 线程安全持有。 */
    struct Client {
        uint32_t id = 0;
        wire_socket_t sock = kWireInvalidSocket;
        std::string ip;
        int port = 0;
        std::thread th;
        mutable std::mutex wmutex;      ///< 保护 send 的写操作
        std::atomic<bool> closed;       ///< 已请求关闭
        std::atomic<bool> finished;     ///< reader 线程已跑到最后一行（可安全 join）
        std::atomic<uint64_t> lastRecvMs;   ///< 最近收到字节的单调毫秒

        Client(void) : closed(false), finished(false), lastRecvMs(0) {}
    };

    /** @brief accept 线程主循环。 */
    void acceptLoop(void);
    /** @brief 单连接 reader 主循环。 */
    void readerLoop(std::shared_ptr<Client> c);

    /** @brief 从在册表摘除并断开（不 join，由 stop 统一 join）。 */
    void dropClient(uint32_t clientId, const std::string &why);

    WireServerSink *sink_ = nullptr;            ///< 事件回调
    std::atomic<bool> running_;                 ///< 运行标志
    std::atomic<bool> stopRequested_;           ///< 停止请求
    wire_socket_t listenSock_ = kWireInvalidSocket;  ///< 监听套接字
    int boundPort_ = 0;                         ///< 绑定后的端口
    int maxClients_ = 8;                        ///< 上限
    std::thread acceptThread_;                  ///< accept 线程
    std::atomic<uint32_t> nextClientId_;        ///< 客户端 id 分配器
    mutable std::mutex clientsMutex_;           ///< 保护 clients_
    std::map<uint32_t, std::shared_ptr<Client> > clients_;   ///< 在册连接
    std::vector<std::shared_ptr<Client> > retired_;          ///< 已摘除待 join
};

/** @brief 单调时钟毫秒（不受系统时间跳变影响）。 */
uint64_t steadyNowMs(void);

/**
 * @brief 给套接字设 TCP_NODELAY（小帧低延迟）。
 * @return 是否设置成功（失败不影响功能，仅延迟略高）
 */
bool setTcpNoDelay(wire_socket_t sock);

/** @brief 关闭套接字（Windows 需 shutdown+closesocket）。 */
void closeSocketGracefully(wire_socket_t sock);

}  // namespace netbridge
