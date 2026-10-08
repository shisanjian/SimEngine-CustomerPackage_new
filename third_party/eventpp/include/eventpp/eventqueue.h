#pragma once

/**
 * 精简版 eventpp::EventQueue（enqueue + process）。
 * API 子集兼容 https://github.com/wqking/eventpp
 *
 * 派发顺序：priority 数值越小越先（与 OMNeT++ schedulingPriority 一致）；
 * 相同 priority 按入队序号 FIFO。未指定时 priority=0。
 */

#include "eventpp/callbacklist.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <utility>

namespace eventpp {

template <typename Event, typename Prototype, typename Policies = void>
class EventQueue;

/**
 * @brief 按事件类型分发的线程安全事件队列：可入队、同步派发与批量处理。
 */
template <typename Event, typename Arg, typename Policies>
class EventQueue<Event, void(Arg), Policies> {
public:
    typedef CallbackList<void(Arg)> CallbackListType;           ///< 单事件类型的回调列表
    typedef typename CallbackListType::Handle Handle;           ///< 监听句柄类型
    typedef typename CallbackListType::Callback Callback;       ///< 监听回调类型
    typedef typename std::decay<Arg>::type ArgValue;            ///< 入队参数值类型

    /** @brief 为指定事件追加监听回调并返回句柄。 */
    Handle appendListener(const Event &event, const Callback &callback) {
        std::lock_guard<std::mutex> lock(mu_);
        return listeners_[event].append(callback);
    }

    /** @brief 按事件与句柄移除监听，成功返回 true。 */
    bool removeListener(const Event &event, const Handle &handle) {
        std::lock_guard<std::mutex> lock(mu_);
        typename std::map<Event, CallbackListType>::iterator it = listeners_.find(event);
        if (it == listeners_.end()) {
            return false;
        }
        return it->second.remove(handle);
    }

    /** @brief 将事件与参数入队（优先级 0）并唤醒等待线程。 */
    void enqueue(const Event &event, const ArgValue &arg) {
        enqueue(event, arg, 0);
    }

    /**
     * @brief 带优先级入队。
     * @param priority 数值越小越先派发；相同值按入队先后（FIFO）
     */
    void enqueue(const Event &event, const ArgValue &arg, int priority) {
        QueuedItem item;
        item.event = event;
        item.arg = arg;
        {
            std::lock_guard<std::mutex> lock(mu_);
            const std::uint64_t seq = nextSeq_++;
            queue_.insert(std::make_pair(std::make_pair(priority, seq), item));
        }
        cv_.notify_one();
    }

    /** @brief 立即同步派发事件给当前监听列表（不入队）。 */
    void dispatch(const Event &event, const ArgValue &arg) {
        CallbackListType list;
        {
            std::lock_guard<std::mutex> lock(mu_);
            typename std::map<Event, CallbackListType>::iterator it = listeners_.find(event);
            if (it == listeners_.end()) {
                return;
            }
            list = it->second;
        }
        list(arg);
    }

    /** @brief 取出并派发当前最高优先级（并列则最早入队）的一项，队列空则返回 false。 */
    bool processOne() {
        QueuedItem item;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (queue_.empty()) {
                return false;
            }
            typename QueueMap::iterator it = queue_.begin();
            item = it->second;
            queue_.erase(it);
        }
        dispatch(item.event, item.arg);
        return true;
    }

    /** @brief 处理队列中全部事件，若曾处理过则返回 true。 */
    bool process() {
        bool any = false;
        while (processOne()) {
            any = true;
        }
        return any;
    }

    /** @brief 判断待处理队列是否为空。 */
    bool emptyQueue() const {
        std::lock_guard<std::mutex> lock(mu_);
        return queue_.empty();
    }

    /** @brief 阻塞等待直至队列非空。 */
    void wait() const {
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait(lock, [this]() { return !queue_.empty(); });
    }

    /** @brief 在时限内等待队列非空，超时返回 false。 */
    template <typename Rep, typename Period>
    bool waitFor(const std::chrono::duration<Rep, Period> &duration) const {
        std::unique_lock<std::mutex> lock(mu_);
        return cv_.wait_for(lock, duration, [this]() { return !queue_.empty(); });
    }

private:
    /** @brief 队列中的一项：事件键 + 参数值。 */
    struct QueuedItem {
        Event event;   ///< 事件键
        ArgValue arg;  ///< 随事件携带的参数
    };

    typedef std::map<std::pair<int, std::uint64_t>, QueuedItem> QueueMap;

    mutable std::mutex mu_;                          ///< 保护监听表与队列的互斥锁
    mutable std::condition_variable cv_;             ///< 队列非空时的条件变量
    std::map<Event, CallbackListType> listeners_;    ///< 按事件键索引的监听回调表
    QueueMap queue_;                                 ///< 按 (priority, seq) 排序的待处理队列
    std::uint64_t nextSeq_ = 0;                      ///< 入队序号，保证同优先级 FIFO
};

}  // namespace eventpp
