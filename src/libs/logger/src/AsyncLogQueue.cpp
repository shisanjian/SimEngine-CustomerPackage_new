/**
 * @file AsyncLogQueue.cpp
 * @brief 异步日志队列：仿真线程入队即返回，写线程阻塞取出。
 *
 * 满队列策略：
 *   Block      —— 短等待（mustKeep 100ms / 普通 5ms），避免卡死仿真循环
 *   DropOldest —— 丢掉最旧一条再入队
 *   DropLowest —— 普通日志直接丢弃；mustKeep（ERROR/FATAL）则挤掉旧记录
 */

#include "AsyncLogQueue.h"  // 本类声明

#include <chrono>  // milliseconds：wait_for 超时

namespace simlogger {

/** @brief 构造：容量至少 1024，避免配置写成 0 导致无法入队；初始 running=true 允许 push。 */
AsyncLogQueue::AsyncLogQueue(std::size_t capacity, LogOverflowPolicy policy)
    : capacity_(capacity == 0 ? 1024 : capacity),  // 0 视为无效配置，换成安全下限
      policy_(policy),
      running_(true) {}

/** @brief 析构先 stop，防止写线程还在 wait 时条件变量被销毁。 */
AsyncLogQueue::~AsyncLogQueue(void) {
    stop();
}

/** @brief 调用方必须已持有 mu_。丢掉最旧一条，给新记录腾位。 */
bool AsyncLogQueue::dropOneUnlocked(void) {
    if (queue_.empty()) {        // 空队列无东西可丢
        return false;
    }
    queue_.pop_front();          // 最旧在队头
    return true;
}

/**
 * @brief 入队。mustKeep=true 时（ERROR/FATAL）宁可丢旧也要留下新记录。
 * 返回 false 表示本条被丢弃，调用方对 mustKeep 还会尝试同步 dispatch。
 */
bool AsyncLogQueue::push(LogRecord record, bool mustKeep) {
    std::unique_lock<std::mutex> lock(mu_);  // unique_lock：Block 策略下需要 wait_for 临时解锁
    if (!(running_)) {                         // 已经 shutdown，拒绝新日志
        return false;
    }
    if (queue_.size() >= capacity_) {        // 已满，按策略处理
        if (policy_ == LogOverflowPolicy::Block) {
            cv_.wait_for(lock, std::chrono::milliseconds(mustKeep ? 100 : 5));  // 短等空位，超时继续往下看
        } else if ((policy_ == LogOverflowPolicy::DropOldest) || (mustKeep)) {
            dropOneUnlocked();               // 丢最旧，或 ERROR/FATAL 强制腾位
        } else {
            return false;                    // DropLowest 且不是 mustKeep：直接丢这条新日志
        }
        if (queue_.size() >= capacity_) {    // 等完/丢完仍满
            if (mustKeep) {
                dropOneUnlocked();           // 最后再挤一次旧记录
            } else {
                return false;                // 普通日志放弃
            }
        }
    }
    queue_.push_back(std::move(record));     // 搬进队尾，避免再拷贝字符串
    cv_.notify_one();                        // 唤醒一个正在 pop 的写线程
    return true;
}

/** @brief 取队头。空则最多等 timeoutMs；stop 后若仍空立刻 false。成功时把记录 move 到 *out。 */
bool AsyncLogQueue::pop(LogRecord *out, int timeoutMs) {
    if (!(out)) {                              // 调用约定：必须提供输出槽
        return false;
    }
    std::unique_lock<std::mutex> lock(mu_);
    if (queue_.empty()) {
        if (!(running_)) {                     // 停止且无残留：写线程应退出
            return false;
        }
        cv_.wait_for(lock, std::chrono::milliseconds(timeoutMs));  // 等 push 或 stop
    }
    if (queue_.empty()) {                    // 超时或被假唤醒，仍无数据
        return false;
    }
    *out = std::move(queue_.front());        // 交给写线程
    queue_.pop_front();                      // 腾出容量
    cv_.notify_all();                        // 唤醒可能因 Block 而等待的生产者
    return true;
}

/** @brief 只唤醒，不停止。当前写循环主要靠 pop 超时轮询 stopping 标志。 */
void AsyncLogQueue::wake(void) {
    std::lock_guard<std::mutex> lock(mu_);
    cv_.notify_all();
}

/** @brief 标记停止并唤醒所有等待者，让写线程从 wait_for 返回后检查 empty 并退出。 */
void AsyncLogQueue::stop(void) {
    std::lock_guard<std::mutex> lock(mu_);
    running_ = false;
    cv_.notify_all();
}

bool AsyncLogQueue::empty(void) const {
    std::lock_guard<std::mutex> lock(mu_);  // const 方法锁 mutable mu_
    return queue_.empty();
}

std::size_t AsyncLogQueue::size(void) const {
    std::lock_guard<std::mutex> lock(mu_);
    return queue_.size();
}

}  // namespace simlogger
