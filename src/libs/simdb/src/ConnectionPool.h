#pragma once

/**
 * @file ConnectionPool.h
 * @brief 只在 libsimdb 内部使用的连接池，不装给插件。
 *
 * 负责连接的创建、借出、归还、断线后的重试和关闭。
 * 槽位数量在构造时固定，不会在运行中改大小。
 * Lease 离开作用域就归还连接；空 Lease 表示这次没有借到。
 */

#include "DatabaseConfig.h"
#include "OdbcConnection.h"

#include <condition_variable>
#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace simdb {

// 连接池负责复用 DM8 ODBC 连接，避免每一次增删改查都重新登录数据库。
// 连接池本身是线程安全的，可同时被多个插件、模型和异步写线程使用。
class ConnectionPool : public std::enable_shared_from_this<ConnectionPool> {
public:
    // Lease 是连接的 RAII 使用凭证：拿到连接后正常离开作用域即可自动归还。
    class Lease {
    public:
        // 空 Lease 表示借连接失败；可直接用 if (!lease) 判断。
        Lease(void);
        /**
         * @brief 析构时自动归还连接，是连接池安全性的关键。
         */
        ~Lease(void);
        // Lease 不能复制，只能移动，保证同一连接不会出现两个所有者。
        Lease(Lease &&other) noexcept;
        Lease &operator=(Lease &&other) noexcept;
        Lease(const Lease &) = delete;
        Lease &operator=(const Lease &) = delete;

        /**
         * @brief 让上层可以像使用指针一样调用 query/execute/begin 等操作。
         */
        OdbcConnection *operator->(void) const { return connection_; }
        /**
         * @brief 获取原始指针；指针只在当前 Lease 生命周期内有效。
         */
        OdbcConnection *get(void) const { return connection_; }
        /**
         * @brief 判断当前 Lease 是否确实持有一个连接。
         */
        explicit operator bool(void) const { return connection_ != nullptr; }
        /**
         * @brief 发生连接级错误时标记为损坏，归还时连接池会销毁并重新建立它。
         */
        void markBroken(void) { broken_ = true; }

    private:
        friend class ConnectionPool;
        Lease(const std::shared_ptr<ConnectionPool> &pool, std::size_t slot,
              OdbcConnection *connection);
        void release(void);

        std::shared_ptr<ConnectionPool> pool_;
        std::size_t slot_;
        OdbcConnection *connection_;
        bool broken_;
    };

    /**
     * @brief 创建固定槽位池并预热最少连接；不公开给库调用方。
     */
    static std::shared_ptr<ConnectionPool> create(const DatabaseConfig &config,
                                                  std::string *error);
    /**
     * @brief 析构时会等待所有 Lease 归还后再释放 ODBC 环境。
     */
    ~ConnectionPool(void);

    /**
     * @brief 借出独占连接；无空闲连接时按配置限时等待。
     * @param error 失败原因，可为空。
     * @return 有效 Lease 或空凭证；物理登录仍受驱动登录超时约束。
     */
    Lease acquire(std::string *error);
    /**
     * @brief 拒绝新借用并等待活动槽位清零，先 DBC 后 ENV 释放。
     */
    void shutdown(void);

private:
    // 每个 Entry 对应池中的一个连接槽位；inUse 防止同一连接被并发借出。
    struct Entry {
        std::unique_ptr<OdbcConnection> connection;
        bool inUse = false; // 借出、建连或关闭期间都占用槽位，禁止其他线程重用。
        std::chrono::steady_clock::time_point retryAt{};
        std::string lastError;
    };

    explicit ConnectionPool(const DatabaseConfig &config);
    /**
     * @brief 完成 ODBC 环境初始化，并预热 minPoolSize 条连接。
     */
    bool start(std::string *error);
    /**
     * @brief 把连接归还到指定槽位，并按 broken 标记决定是否丢弃它。
     */
    void release(std::size_t slot, bool broken);

    DatabaseConfig config_;            // 池的大小、超时和 DM8 登录参数。
    SQLHENV environment_;              // 所有连接共享的 ODBC 环境句柄。
    std::vector<Entry> entries_;       // 固定 maxSize 个槽位，物理连接按需从 minSize 增长。
    std::mutex mutex_;                 // 保护 entries_、inUse、关闭状态和活跃数量。
    std::condition_variable condition_; // 连接归还或关闭时唤醒等待线程。
    bool shuttingDown_;                // true 后禁止继续借出连接。
    bool closed_ = false;              // 资源真正释放后才置位，供并发 shutdown 等待。
    std::size_t activeLeases_;         // 当前已借出的 Lease 数量，用于安全关闭。
};

}  // namespace simdb
