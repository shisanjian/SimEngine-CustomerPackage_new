/**
 * @file ConnectionPool.cpp
 * @brief DM8 连接池。槽位数量固定，物理连接从 minSize 起按需增加到 maxSize。
 *
 * Lease 是借出的凭证。离开作用域会归还连接；若上面还挂着事务，先尝试回滚。
 * 建连放在池锁外面，避免一次慢登录挡住其它线程还连接。
 * 关闭时先等所有借出和正在建连的槽位结束，再释放连接句柄，最后释放 ODBC 环境。
 */

#include "ConnectionPool.h"
#include <chrono>
#include <stdexcept>
#include <utility>

namespace simdb {
namespace {
/** ***************************************************************************
 * @brief 统一识别 ODBC 成功和带提示的成功返回码。
 *****************************************************************************/
bool succeeded(SQLRETURN code) { return code == SQL_SUCCESS || code == SQL_SUCCESS_WITH_INFO; }
}

/** ***************************************************************************
 * @brief Lease 独占一条连接，支持移动；离开作用域自动归还，遗留事务先回滚。
 *****************************************************************************/
ConnectionPool::Lease::Lease(void) : slot_(0), connection_(nullptr), broken_(false) {}
/** ***************************************************************************
 * @brief 创建独占借用凭证，以强引用保证借出期间池不会析构。
 *****************************************************************************/
ConnectionPool::Lease::Lease(const std::shared_ptr<ConnectionPool>& pool, std::size_t slot,
                             OdbcConnection* connection)
    : pool_(pool), slot_(slot), connection_(connection), broken_(false) {}
/** ***************************************************************************
 * @brief 作用域结束自动归还连接，包含残留事务防御性回滚。
 *****************************************************************************/
ConnectionPool::Lease::~Lease(void) { release(); }
/** ***************************************************************************
 * @brief 移动凭证并清空源指针，确保一条连接只归还一次。
 *****************************************************************************/
ConnectionPool::Lease::Lease(Lease&& other) noexcept
    : pool_(std::move(other.pool_)), slot_(other.slot_), connection_(other.connection_), broken_(other.broken_) {
    other.connection_ = nullptr;
}
/** ***************************************************************************
 * @brief 移动赋值前先归还旧连接，再接管新凭证。
 *****************************************************************************/
ConnectionPool::Lease& ConnectionPool::Lease::operator=(Lease&& other) noexcept {
    if (this != &other) {
        release();
        pool_ = std::move(other.pool_);
        slot_ = other.slot_;
        connection_ = other.connection_;
        broken_ = other.broken_;
        other.connection_ = nullptr;
    }
    return *this;
}
/** ***************************************************************************
 * @brief 归还凭证；未完成事务必须先回滚，坏连接交由池淘汰。
 *****************************************************************************/
void ConnectionPool::Lease::release(void) {
    if ((pool_) && (connection_)) {
        // 归还之前清理残留事务；回滚失败的连接只能销毁，不能传给下一个调用者。
        try {
            if ((!(broken_)) && (!(connection_->isBroken())) && (connection_->hasTransaction())) {
                if (!(connection_->rollback().ok())) {
                broken_ = true;
            }
            }
        } catch (...) { broken_ = true; }
        pool_->release(slot_, (broken_) || (connection_->isBroken()));
    }
    pool_.reset();
    connection_ = nullptr;
}

/** ***************************************************************************
 * @brief 创建并预热唯一服务内部的池；环境句柄始终晚于物理连接释放。
 *****************************************************************************/
ConnectionPool::ConnectionPool(const DatabaseConfig& config)
    : config_(config), environment_(SQL_NULL_HENV), shuttingDown_(false), activeLeases_(0) {}
/** ***************************************************************************
 * @brief 析构兜底关闭池，等待借用和锁外建连完成。
 *****************************************************************************/
ConnectionPool::~ConnectionPool(void) { shutdown(); }
/** ***************************************************************************
 * @brief 创建并预热池；失败由局部 RAII 回收已创建资源。
 *****************************************************************************/
std::shared_ptr<ConnectionPool> ConnectionPool::create(const DatabaseConfig& config, std::string* error) {
    auto pool = std::shared_ptr<ConnectionPool>(new ConnectionPool(config));
    if (!(pool->start(error))) {
        return {};
    }
    return pool;
}
/** ***************************************************************************
 * @brief 创建共享 ODBC ENV 和固定槽位，预热 minSize 条物理连接。
 *****************************************************************************/
bool ConnectionPool::start(std::string* error) {
    if ((!(config_.maxPoolSize)) || (config_.minPoolSize > config_.maxPoolSize)) {
        if (error) {
            *error = "invalid pool size";
        }
        return false;
    }
    auto rc = SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &environment_);
    if (!(succeeded(rc))) { if (error) {
        *error = "SQLAllocHandle(ENV) failed";
    } return false; }
    rc = SQLSetEnvAttr(environment_, SQL_ATTR_ODBC_VERSION,
        reinterpret_cast<SQLPOINTER>(static_cast<SQLULEN>(SQL_OV_ODBC3)), 0);
    if (!(succeeded(rc))) { if (error) {
        *error = "SQLSetEnvAttr(ODBC3) failed";
    } return false; }
    // 一次分配固定槽位，之后不会 resize；锁外建连时槽位引用保持稳定。
    entries_.resize(config_.maxPoolSize);
    for (std::size_t i = 0; i < config_.minPoolSize; ++i) {
        auto connection = std::unique_ptr<OdbcConnection>(new OdbcConnection);
        if (!(connection->open(environment_, config_, error))) {
            return false;
        }
        entries_[i].connection = std::move(connection);
    }
    return true;
}

/** ***************************************************************************
 * @brief 先借空闲连接；没有连接时预约槽位、锁外建连；池满时限时等待。
 *****************************************************************************/
ConnectionPool::Lease ConnectionPool::acquire(std::string* error) {
    if (error) {
        error->clear();
    }
    std::unique_lock<std::mutex> lock(mutex_);
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(config_.acquireTimeoutMs);
    while (1) {
        if (shuttingDown_) { if (error) {
            *error = "database pool is shutting down";
        } return {}; }
        // 必须先扫描所有已建立连接，再考虑建连，避免一个坏槽位影响可用连接。
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            auto& entry = entries_[i];
            if ((!(entry.inUse)) && (entry.connection)) {
                entry.inUse = true;
                ++activeLeases_;
                return Lease(shared_from_this(), i, entry.connection.get());
            }
        }
        auto wakeAt = deadline;
        std::string lastError;
        const auto now = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            auto& entry = entries_[i];
            if ((entry.inUse) || (entry.connection)) {
                continue;
            }
            if (!(entry.lastError.empty())) {
                lastError = entry.lastError;
            }
            if (entry.retryAt > now) {
                if (entry.retryAt < wakeAt) {
                    wakeAt = entry.retryAt;
                }
                continue;
            }
            entry.inUse = true;
            ++activeLeases_; // 建连也计入活跃操作，shutdown 不能提前释放 ENV。
            lock.unlock(); // 慢登录放在池锁外，其他线程仍能归还已有连接。
            std::unique_ptr<OdbcConnection> connection;
            std::string reason;
            bool opened = false;
            try {
                connection.reset(new OdbcConnection);
                opened = connection->open(environment_, config_, &reason);
            } catch (const std::exception& exception) { reason = exception.what(); }
            catch (...) { reason = "unexpected connection exception"; }
            lock.lock(); // 回到锁内重新检查关闭状态，不能用建连前的状态。
            if ((opened) && (!(shuttingDown_))) {
                entry.connection = std::move(connection);
                entry.lastError.clear();
                return Lease(shared_from_this(), i, entry.connection.get());
            }
            // 关闭失败对象可能涉及网络操作，仍保持槽位预约，但不占池锁。
            lock.unlock();
            connection.reset();
            lock.lock();
            entry.inUse = false;
            --activeLeases_;
            entry.lastError = reason;
            entry.retryAt = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(config_.reconnectIntervalMs);
            condition_.notify_all();
            if (error) {
                *error = shuttingDown_ ? "database pool is shutting down" : reason;
            }
            return {}; // 每个请求最多新建一次；后续请求按 retryAt 恢复，不重复执行 SQL。
        }
        if (now >= deadline) {
            if (error) {
                *error = lastError.empty() ? "timed out waiting for a database connection" : lastError;
            }
            return {};
        }
        condition_.wait_until(lock, wakeAt); // 归还、关闭或重连冷却到期都会重新检查。
    }
}

/** ***************************************************************************
 * @brief 归还健康连接；坏连接在锁外销毁，避免影响其他连接的借还。
 *****************************************************************************/
void ConnectionPool::release(std::size_t slot, bool broken) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto& entry = entries_[slot]; // 有 Lease 时 shutdown 不会移动 entries_。
    if (broken) {
        auto retired = std::move(entry.connection);
        lock.unlock();
        retired.reset();
        lock.lock();
        entry.retryAt = {}; // 已有连接刚断开，允许下一请求立即重建一次。
    }
    entry.inUse = false;
    --activeLeases_;
    condition_.notify_all();
}

/** ***************************************************************************
 * @brief 停止借出，等待建连和 Lease 归还，先释放连接再释放共享 ENV。
 *****************************************************************************/
void ConnectionPool::shutdown(void) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (closed_) {
        return;
    }
    if (shuttingDown_) { condition_.wait(lock, [this] { return closed_; }); return; }
    shuttingDown_ = true;
    condition_.notify_all();
    condition_.wait(lock, [this] { return activeLeases_ == 0; }); // 也等待正在锁外建连/销毁的槽位。
    std::vector<Entry> retired;
    retired.swap(entries_);
    lock.unlock();
    retired.clear(); // 先销毁所有 DBC，再释放它们依赖的 ENV。
    if (environment_ != SQL_NULL_HENV) {
        SQLFreeHandle(SQL_HANDLE_ENV, environment_);
        environment_ = SQL_NULL_HENV;
    }
    lock.lock();
    closed_ = true;
    condition_.notify_all();
}
} // namespace simdb
