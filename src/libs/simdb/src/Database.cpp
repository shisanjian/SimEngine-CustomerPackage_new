/**
 * @file Database.cpp
 * @brief 进程内唯一的数据库服务：初始化、连接池、同步 SQL 和异步写队列。
 *
 * 宿主启动时调用 initialize，退出前调用 shutdown。插件只使用 instance()，
 * 不要自己创建或关闭。单例用 new 放在堆上，不在动态库卸载时析构，
 * 否则工作线程已经消失，join 会卡住。
 *
 * 普通 query/execute 每次从池里借一条连接，返回时归还。
 * executeAsync 把写入放进有界队列，由本服务自己的线程执行。
 * 事务固定占用一条连接，提交或回滚后立刻归还。
 */

#include "simdb/Database.h"
#include "ConnectionPool.h"
#include "DatabaseConfig.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <limits.h>
#  include <unistd.h>
#endif

namespace simdb {
namespace {
/** ***************************************************************************
 * @brief 确定配置文件位置；显式路径 > 环境变量 > 程序目录及工作目录。
 *****************************************************************************/
std::string executableDirectory(void) {
#if defined(_WIN32)
    wchar_t wide[32768];
    const DWORD count = GetModuleFileNameW(nullptr, wide, 32768);
    if ((count == 0) || (count >= 32768)) {
        return ".";
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(count),
                                           nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) {
        return ".";
    }
    std::string path(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(count),
                        &path[0], bytes, nullptr, nullptr);
#else
    char buffer[PATH_MAX] = {};
    const auto length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if ((length <= 0) || (static_cast<std::size_t>(length) >= sizeof(buffer) - 1)) {
        return ".";
    }
    const std::string path(buffer, static_cast<std::size_t>(length));
#endif
    const auto slash = path.find_last_of("\\/");
    if (slash == std::string::npos) {
        return ".";
    }
    return path.substr(0, slash);
}

// 空路径时先看 SIMENGINE_DB_CONFIG，再按可执行文件位置找 config/database.json。
// 三个候选都打不开时，仍返回第一个路径，后面打开文件会报出具体错误。
std::string findConfigPath(const std::string& requested) {
    if (!(requested.empty())) {
        return requested;
    }
    const char* environment = std::getenv("SIMENGINE_DB_CONFIG");
    if ((environment) && (*environment)) {
        return environment;
    }
    const std::string directory = executableDirectory();
    const std::string candidates[3] = {directory + "/../config/database.json",
        directory + "/config/database.json", "config/database.json"};
    for (const auto &candidate : candidates) {
        std::ifstream input(candidate);
        if (input) {
            return candidate;
        }
    }
    return candidates[0];
}

/** ***************************************************************************
 * @brief 在指定池执行一次写入；失败返回结果，不自动重放 SQL。
 *****************************************************************************/
ExecResult executeOnPool(const std::shared_ptr<ConnectionPool>& pool,
                         const std::string& sql, const std::vector<DbValue>& params) {
    std::string error;
    auto lease = pool->acquire(&error);
    if (!(lease)) {
        return ExecResult::failed(error);
    }
    return lease->execute(sql, params);
}
} // namespace

struct Database::Impl {
    using Task = std::function<void()>;
    std::mutex lifecycle; // 只串行 initialize/shutdown，普通查询不持有此锁。
    mutable std::mutex mutex; // 保护服务状态、池快照、队列及任务计数。
    std::condition_variable work, flushed;
    std::shared_ptr<ConnectionPool> pool; // 唯一池的强引用；SQL 入口只获取它的快照。
    DatabaseConfig config;
    std::string error;
    std::deque<Task> queue; // 有界异步待执行任务队列，容量来自 JSON。
    std::vector<std::thread> workers; // 服务统一管理工作线程，插件不各建一套。
    std::size_t activeTasks = 0; // 已取出队列但尚未完成的任务也计入 flush 条件。
    bool attempted = false; // 首次初始化之后，失败不能由普通请求无限重试。
    bool stopping = false; // 关闭入口标志；已接受的任务仍会被排空。
    bool initializing = false; // 并发首次调用需等生命周期锁完成初始化。

    /** ***************************************************************************
     * @brief 取得池的强引用；关闭后新调用拿不到池，旧快照仍保持对象有效。
     *****************************************************************************/
    std::shared_ptr<ConnectionPool> snapshot(void) const {
        std::lock_guard<std::mutex> lock(mutex);
        return stopping ? nullptr : pool;
    }

    /** ***************************************************************************
     * @brief FIFO 取任务，锁外执行；收到关闭信号后先排空已接受任务。
     *****************************************************************************/
    void workerLoop(void) {
        while (1) {
            Task task;
            {
                std::unique_lock<std::mutex> lock(mutex);
                work.wait(lock, [this] { return stopping || !(queue.empty()); });
                if ((stopping) && (queue.empty())) {
                    return;
                }
                task = std::move(queue.front());
                queue.pop_front();
                ++activeTasks;
            }
            task(); // 任务自身捕获异常并完成 promise，不让 SQL 阻塞队列锁。
            {
                std::lock_guard<std::mutex> lock(mutex);
                --activeTasks;
                if ((queue.empty()) && (activeTasks == 0)) {
                    flushed.notify_all();
                }
            }
        }
    }
};

struct Transaction::Impl {
    explicit Impl(ConnectionPool::Lease value) : lease(std::move(value)) {}
    ConnectionPool::Lease lease; // 事务期间独占同一物理连接。
    bool active = true;
};

/** ***************************************************************************
 * @brief 构造唯一服务；此处只分配状态，不进行网络访问。
 *****************************************************************************/
Database::Database(void) : impl_(new Impl) {}
/** ***************************************************************************
 * @brief 进程退出时兜底关闭服务；普通插件不得主动销毁单例。
 *****************************************************************************/
Database::~Database(void) { shutdown(); }
/** ***************************************************************************
 * @brief 返回共享库中唯一服务对象；局部静态初始化天然线程安全。
 *****************************************************************************/
Database& Database::instance(void) {
    // 对象留到进程结束再由系统回收。若在动态库卸载阶段析构，工作线程已经没了，join 会卡住。
    // 宿主和测试退出前要调用 shutdown()，那时线程还在，连接可以正常关掉。
    static Database *service = new Database;
    return *service;
}

/** ***************************************************************************
 * @brief 显式初始化或恢复；已经可用时重复调用不会创建第二个池。
 *****************************************************************************/
bool Database::initialize(const std::string& path) { return initializeImpl(path, false); }

/** ***************************************************************************
 * @brief 串行初始化/恢复；先准备资源，全部成功后才发布可用池。
 * @param path 显式配置路径；空值按约定查找。
 * @param automatic true 表示普通 API 触发的首次懒初始化。
 * @return 成功可用返回 true；失败保留服务级错误，不终止进程。
 * @note 生命周期锁只串行启停；SQL 调用不持有它。
 *****************************************************************************/
bool Database::initializeImpl(const std::string& path, bool automatic) {
    std::lock_guard<std::mutex> lifecycle(impl_->lifecycle); // 启停互斥，防止同时创建第二个池。
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        // 自动初始化只允许发生一次；关闭或初始化失败后由宿主显式 initialize 恢复。
        if ((automatic) && (impl_->attempted)) {
            return (impl_->pool) && (!(impl_->stopping));
        }
        if ((impl_->pool) && (!(impl_->stopping))) {
            return true;
        }
        impl_->attempted = true;
        impl_->initializing = true;
    }
    DatabaseConfig config;
    std::string error;
    std::shared_ptr<ConnectionPool> pool; // 唯一池的强引用；SQL 入口只获取它的快照。
    std::vector<std::thread> workers; // 服务统一管理工作线程，插件不各建一套。
    try {
        if (!(loadDatabaseConfigFile(findConfigPath(path), &config, &error))) {
            throw std::runtime_error(error);
        }
        const char* password = std::getenv("SIMENGINE_DB_PASSWORD");
        if (password) {
            config.password = password;
        } // 环境变量存在时允许覆盖为空密码。
        if (!(config.enabled)) {
            throw std::runtime_error("database is disabled");
        }
        pool = ConnectionPool::create(config, &error);
        if (!(pool)) {
            throw std::runtime_error(error);
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            impl_->stopping = false;
        }
        // 在发布池之前完整启动 worker；创建线程失败也必须回收已启动的线程。
        if (config.asyncWriteEnabled) {
            workers.reserve(config.asyncWorkers);
            for (std::size_t i = 0; i < config.asyncWorkers; ++i) {
                workers.emplace_back([this] { impl_->workerLoop(); });
            }
        }
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            impl_->config = config;
            impl_->pool = std::move(pool); // 只在所有预热/线程启动成功后发布资源。
            impl_->workers.swap(workers);
            impl_->error.clear();
            impl_->initializing = false;
        }
        return true;
    } catch (const std::exception& exception) {
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            impl_->stopping = true;
            impl_->error = exception.what();
            impl_->initializing = false;
        }
        impl_->work.notify_all();
        for (auto &worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        } // 等待后台任务结束，不强杀写线程。
        if (pool) {
            pool->shutdown();
        }
        return false; // 不终止仿真；调用方可检查 lastError 后决定何时恢复。
    }
}

/** ***************************************************************************
 * @brief 停止接受新请求，排空异步任务，等待借出的连接归还后释放资源。
 *****************************************************************************/
void Database::shutdown(void) {
    std::lock_guard<std::mutex> lifecycle(impl_->lifecycle); // 启停互斥，防止同时创建第二个池。
    std::shared_ptr<ConnectionPool> pool; // 唯一池的强引用；SQL 入口只获取它的快照。
    std::vector<std::thread> workers; // 服务统一管理工作线程，插件不各建一套。
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->attempted = true; // 关闭后普通 query 不会意外触发重新启动。
        impl_->stopping = true;
        pool = impl_->pool;
        workers.swap(impl_->workers);
        impl_->error = "database service is shut down";
    }
    impl_->work.notify_all();
    for (auto &worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    } // 等待后台任务结束，不强杀写线程。
    // 已接受异步任务捕获了池快照，不经过 stopping 检查；因此这里可以等它们写完。
    if (pool) {
        pool->shutdown();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pool.reset();
    }
}

/** ***************************************************************************
 * @brief 查询服务状态或最近一次服务级错误，不返回内部对象的引用。
 *****************************************************************************/
bool Database::isAvailable(void) const { return static_cast<bool>(impl_->snapshot()); }
/** ***************************************************************************
 * @brief 复制最近的服务级错误，不返回受锁保护字符串的借用引用。
 *****************************************************************************/
std::string Database::lastError(void) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->error;
}
/** ***************************************************************************
 * @brief 仅首次 API 允许懒初始化；失败/关闭后必须由宿主显式恢复。
 *****************************************************************************/
bool Database::ensureInitialized(void) {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if ((impl_->attempted) && (!(impl_->initializing))) {
            return (impl_->pool) && (!(impl_->stopping));
        }
    }
    return initializeImpl({}, true);
}

/** ***************************************************************************
 * @brief 同步查询/写入自动借还连接；关闭竞态中的空快照返回错误。
 *****************************************************************************/
QueryResult Database::query(const std::string& sql, const std::vector<DbValue>& params) {
    if (!(ensureInitialized())) {
        return QueryResult::failed(lastError());
    }
    const auto pool = impl_->snapshot(); // 强引用使关闭与本次 SQL 并发时对象仍有效。
    if (!(pool)) {
        return QueryResult::failed("database service is stopping");
    }
    std::string error;
    auto lease = pool->acquire(&error);
    if (!(lease)) {
        return QueryResult::failed(error);
    }
    return lease->query(sql, params);
}
/** ***************************************************************************
 * @brief 同步执行非查询 SQL，使用当前池快照并自动归还连接。
 *****************************************************************************/
ExecResult Database::execute(const std::string& sql, const std::vector<DbValue>& params) {
    if (!(ensureInitialized())) {
        return ExecResult::failed(lastError());
    }
    const auto pool = impl_->snapshot(); // 强引用使关闭与本次 SQL 并发时对象仍有效。
    if (!(pool)) {
        return ExecResult::failed("database service is stopping");
    }
    return executeOnPool(pool, sql, params);
}

/** ***************************************************************************
 * @brief 在同一个事务中执行一批参数；任一失败自动回滚。
 *****************************************************************************/
ExecResult Database::executeBatch(const std::string& sql,
                                 const std::vector<std::vector<DbValue>>& rows) {
    if (rows.empty()) {
        return ExecResult::succeeded();
    }
    auto transaction = beginTransaction();
    if (!(transaction)) {
        return ExecResult::failed(lastError().empty() ? "cannot begin transaction" : lastError());
    }
    std::int64_t affected = 0;
    for (const auto &row : rows) {
        const auto result = transaction->execute(sql, row);
        if (!(result.ok())) {
            return result;
        } // Transaction 析构执行回滚，Lease 再归还连接。
        affected += result.affectedRows;
    }
    const auto result = transaction->commit();
    return result.ok() ? ExecResult::succeeded(affected) : result;
}

/** ***************************************************************************
 * @brief 把写操作放入有界队列；拒绝入队时也返回已完成的失败 future。
 *****************************************************************************/
std::future<ExecResult> Database::executeAsync(const std::string& sql,
                                              const std::vector<DbValue>& params) {
    auto promise = std::make_shared<std::promise<ExecResult>>();
    auto result = promise->get_future();
    if (!(ensureInitialized())) {
        promise->set_value(ExecResult::failed(lastError()));
        return result;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if ((impl_->stopping) || (!(impl_->pool)) || (impl_->workers.empty())) {
        promise->set_value(ExecResult::failed("async writes are disabled or service is stopping"));
    } else if (impl_->queue.size() >= impl_->config.asyncQueueSize) {
        promise->set_value(ExecResult::failed("async write queue is full"));
    } else {
        const auto pool = impl_->pool;
        // 值捕获保证调用方返回后 SQL/参数仍然有效，并允许关闭流程排空此任务。
        impl_->queue.emplace_back([pool, promise, sql, params] {
            try { promise->set_value(executeOnPool(pool, sql, params)); }
            catch (const std::exception& error) { promise->set_value(ExecResult::failed(error.what())); }
            catch (...) { promise->set_value(ExecResult::failed("unexpected async database exception")); }
        });
        impl_->work.notify_one();
    }
    return result;
}

/** ***************************************************************************
 * @brief 等待队列和执行中的任务都完成；超时不取消任何已接受任务。
 *****************************************************************************/
bool Database::flushAsyncWrites(int timeoutMs) {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    const auto done = [this] { return impl_->queue.empty() && impl_->activeTasks == 0; }; // 队列空不等于正在执行的任务已完成。
    if (timeoutMs < 0) { impl_->flushed.wait(lock, done); return true; }
    return impl_->flushed.wait_for(lock, std::chrono::milliseconds(timeoutMs), done);
}

/** ***************************************************************************
 * @brief 创建固定连接的事务；失败时记录原因并返回空指针。
 *****************************************************************************/
std::unique_ptr<Transaction> Database::beginTransaction(void) {
    if (!(ensureInitialized())) {
        return {};
    }
    const auto pool = impl_->snapshot(); // 强引用使关闭与本次 SQL 并发时对象仍有效。
    if (!(pool)) {
        return {};
    }
    std::string error;
    auto lease = pool->acquire(&error);
    if (lease) {
        const auto result = lease->begin();
        if (result.ok()) {
            return std::unique_ptr<Transaction>(
            new Transaction(std::unique_ptr<Transaction::Impl>(new Transaction::Impl(std::move(lease)))));
        }
        error = result.error;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->error = error;
    return {};
}

/** ***************************************************************************
 * @brief 事务对象独占连接；提交/回滚完成立即归还，不必等对象析构。
 *****************************************************************************/
Transaction::Transaction(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
/** ***************************************************************************
 * @brief 未提交事务自动回滚；回滚失败标记坏连接，禁止复用。
 *****************************************************************************/
Transaction::~Transaction(void) {
    if ((impl_) && (impl_->active) && (!(impl_->lease->rollback().ok()))) {
        impl_->lease.markBroken();
    }
}
/** ***************************************************************************
 * @brief 在本事务独占的连接上查询；事务已结束则直接返回失败。
 *****************************************************************************/
QueryResult Transaction::query(const std::string& sql, const std::vector<DbValue>& params) {
    if ((!(impl_)) || (!(impl_->active))) {
        return QueryResult::failed("transaction is not active");
    }
    return impl_->lease->query(sql, params);
}
/** ***************************************************************************
 * @brief 在本事务独占的连接上写入，不提前归还连接。
 *****************************************************************************/
ExecResult Transaction::execute(const std::string& sql, const std::vector<DbValue>& params) {
    if ((!(impl_)) || (!(impl_->active))) {
        return ExecResult::failed("transaction is not active");
    }
    return impl_->lease->execute(sql, params);
}
/** ***************************************************************************
 * @brief 只提交一次并立即归还连接；结果不确定时丢弃连接。
 *****************************************************************************/
ExecResult Transaction::commit(void) {
    if ((!(impl_)) || (!(impl_->active))) {
        return ExecResult::failed("transaction is not active");
    }
    auto result = impl_->lease->commit();
    if (!(result.ok())) {
        impl_->lease.markBroken();
    } // 提交结果不确定，禁止自动重试或复用连接。
    impl_->active = false;
    impl_->lease = ConnectionPool::Lease();
    return result;
}
/** ***************************************************************************
 * @brief 显式回滚并立即归还连接；失败也结束本事务对象。
 *****************************************************************************/
ExecResult Transaction::rollback(void) {
    if ((!(impl_)) || (!(impl_->active))) {
        return ExecResult::failed("transaction is not active");
    }
    auto result = impl_->lease->rollback();
    if (!(result.ok())) {
        impl_->lease.markBroken();
    }
    impl_->active = false;
    impl_->lease = ConnectionPool::Lease();
    return result;
}
} // namespace simdb
