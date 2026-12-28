#pragma once

/**
 * @file EventBus.h
 * @brief 基于 eventpp::EventQueue 的进程内类型化发布/订阅
 *
 * 直接传递 C++ 对象（shared_ptr 持有），无序列化。
 *
 *   bus.publish(simapi::StateEvent{...});
 *   bus.publish(simapi::HostQuitEvent("done"), simapi::EventPriority::Urgent);
 *   bus.subscribe<simapi::StateEvent>([](const StateEvent &e){ ... });
 *
 * 异步：enqueue 后由内部线程 process，publish 不阻塞订阅者。
 * 监听器抛出的异常在 subscribe 层隔离：同一次派发的后续监听器、队列里的后续事件继续执行。
 * 同一主题上的发布类型和订阅类型必须是同一个结构体。对不上时记一条错误日志，
 * 不调用那个回调，类型相符的其他订阅继续收到事件。
 *
 * 优先级：数值越小越先派发（与 cMessage::setSchedulingPriority 相同）。
 * 未指定则为 EventPriority::Normal(0)。同优先级保持 FIFO。
 * 比较发生在「队列里同时积压」的事件之间；若工作线程已把先到的 Normal
 * 处理完，后到的 Urgent 无法插到已经完成的回调前面。需要先积压再按
 * 优先级弹出时，用 pauseDispatch / resumeDispatch。
 */

#include "simfw/Export.h"
#include "simfw/PluginScope.h"

#include "simapi/EventPriority.h"
#include "simlogger/PerfStats.h"  // publish 时计入总线队列深度

#include "eventpp/eventqueue.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <typeindex>
#include <typeinfo>
#include <utility>
#include <vector>

namespace simfw {

/** @brief 事件队列中传递的类型擦除载荷。 */
struct EventPayload {
    std::shared_ptr<const void> data; ///< 指向具体事件对象的共享指针
    const std::type_info *type;       ///< 事件的运行时类型信息

    /** @brief 默认构造空载荷。 */
    EventPayload(void) : type(nullptr) {}
    /** @brief 用数据指针与类型信息构造载荷。 */
    EventPayload(std::shared_ptr<const void> d, const std::type_info *t)
        : data(std::move(d)), type(t) {}
};

/** @brief 取事件类型 T 的默认主题名（调用 T::topic()）。 */
template <typename T>
inline const char *eventTopic(void) {
    return T::topic();
}

class SIMFW_API EventBus {
public:
    /** @brief 订阅句柄类型，用于取消订阅。 */
    typedef eventpp::EventQueue<std::string, void(const EventPayload &)>::Handle Handle;

    /** @brief 构造并启动后台处理线程。 */
    EventBus(void);
    /** @brief 停止后台线程并排空队列。 */
    ~EventBus(void);

    /** @brief 禁止拷贝构造。 */
    EventBus(const EventBus &) = delete;
    /** @brief 禁止拷贝赋值。 */
    EventBus &operator=(const EventBus &) = delete;

    /**
     * @brief 向指定主题异步发布类型为 T 的事件。
     * @param priority 数值越小越先处理；默认 Normal(0)，兼容旧调用
     */
    template <typename T>
    void publish(const std::string &topic, T value,
                 int priority = simapi::EventPriority::Normal) {
        checkPublishType(topic, typeid(T));
        std::shared_ptr<T> typed(new T(std::move(value)));
        EventPayload payload(std::shared_ptr<const void>(typed, typed.get()), &typeid(T));
        simlogger::PerfStats::noteBusEnqueued();  // 入队即计数，不等监听器跑完
        queue_.enqueue(topic, payload, priority);
    }

    /**
     * @brief 按 T::topic() 异步发布类型为 T 的事件。
     * @param priority 省略则为 Normal
     */
    template <typename T>
    void publish(T value, int priority = simapi::EventPriority::Normal) {
        publish(std::string(eventTopic<T>()), std::move(value), priority);
    }

    /** @brief 订阅指定主题上类型为 T 的事件，返回可取消的句柄。监听器异常不向外抛。 */
    template <typename T>
    Handle subscribe(const std::string &topic, std::function<void(const T &)> callback) {
        const std::string owner = activePlugin();
        const Handle handle = queue_.appendListener(
            topic, [this, topic, callback, owner](const EventPayload &payload) {
                if ((!(callback)) || (!(payload.data)) || (!(payload.type))) {
                    return;
                }
                if (*payload.type != typeid(T)) {
                    return;  // 发布侧已经报过错，这里只是不把对象交给错误的回调
                }
                PluginActivation activation(owner);
                try {
                    callback(*static_cast<const T *>(payload.data.get()));
                } catch (const std::exception &ex) {
                    noteListenerFault(topic, ex.what());
                } catch (...) {
                    noteListenerFault(topic, "non-std exception");
                }
            });
        rememberSubscriber(topic, typeid(T), handle.id);
        trackOwner(topic, handle, owner);
        subscriptions_.fetch_add(1, std::memory_order_relaxed);
        return handle;
    }

    /** @brief 按 T::topic() 订阅类型为 T 的事件。 */
    template <typename T>
    Handle subscribe(std::function<void(const T &)> callback) {
        return subscribe<T>(std::string(eventTopic<T>()), std::move(callback));
    }

    /** @brief 按主题与句柄取消订阅。 */
    bool unsubscribe(const std::string &topic, const Handle &handle) {
        const bool removed = queue_.removeListener(topic, handle);
        if (removed) {
            forgetSubscriber(handle.id);
            forgetOwner(handle.id);
            subscriptions_.fetch_sub(1, std::memory_order_relaxed);
        }
        return removed;
    }

    /**
     * @brief 摘掉某个插件名下的全部订阅。
     * 宿主自己的订阅（没有插件 id）不会动。返回实际摘掉的条数。
     */
    int unsubscribePlugin(const std::string &pluginId);

    /** @brief 当前还挂在总线上的订阅数。卸载后用来看有没有残留。 */
    int subscriptionCount(void) const { return subscriptions_.load(std::memory_order_relaxed); }

    /** @brief 立即处理队列中已入队的全部事件。调用方线程同步执行回调。 */
    void flush(void) { queue_.process(); }

    /**
     * @brief 暂停派发：publish 仍入队，后台线程不再 process。
     *
     * 用于一次塞入多条不同优先级事件后再按优先级弹出。
     * 未 pause 时，工作线程可能在下一条 publish 之前就把队头处理掉。
     * 本函数不等待正在执行的回调；要等它返回用 waitIdle()。
     */
    void pauseDispatch(void);

    /**
     * @brief 让后台线程不再取新事件，并等到它手里正在执行的回调返回。
     *
     * 已经入队、还没开始的事件留在队列里。卸载插件前先调用本函数，再 flush()，
     * 这样回调不会和 onUnload / delete 叠在一起。函数返回时后台派发仍是暂停的，
     * 用完后要 resumeDispatch()。不要在总线回调里调用，否则会等自己返回。
     */
    void waitIdle(void);

    /**
     * @brief 和 waitIdle 一样，但最多等 timeoutMs 毫秒。
     * 超时返回 false，此时派发仍是暂停的，调用方要 resumeDispatch()。
     * timeoutMs < 0 表示一直等。
     */
    bool waitIdleFor(int timeoutMs);

    /** @brief 恢复派发；已积压的事件按优先级立即开始处理。 */
    void resumeDispatch(void);

    /** @brief 本总线已隔离的监听器异常次数。抛错的订阅仍然保留。 */
    int isolatedListenerFaults(void) const;
    /** @brief 最近一次被隔离的异常说明；没有则空串。 */
    std::string lastListenerFault(void) const;

    /** @brief 同一主题上发布类型和订阅类型不一致的次数。 */
    int typeMismatchCount(void) const;
    /** @brief 最近一次类型不一致的说明；没有则空串。 */
    std::string lastTypeMismatch(void) const;

private:
    /** @brief 后台线程循环：等待并处理事件队列。 */
    void workerLoop(void);
    /** @brief 记下一次监听器故障并写日志。由 subscribe 的包装层调用。 */
    void noteListenerFault(const std::string &topic, const std::string &reason);
    /** @brief 记下这个主题又多了一个订阅类型。和已有类型不同就报错。 */
    void rememberSubscriber(const std::string &topic, const std::type_info &type,
                            unsigned long long handleId);
    /** @brief 退订时放下这个句柄占用的类型。 */
    void forgetSubscriber(unsigned long long handleId);
    /** @brief 记下这条订阅属于哪个插件。owner 为空表示宿主。 */
    void trackOwner(const std::string &topic, Handle handle, const std::string &owner);
    /** @brief 退订时放下归属记录。 */
    void forgetOwner(unsigned long long handleId);
    /** @brief 发布前核对主题上已有的订阅类型。 */
    void checkPublishType(const std::string &topic, const std::type_info &type);
    /** @brief 同一对主题和类型只打一条错误日志，次数每次都累加。 */
    void noteTypeMismatch(const std::string &key, const std::string &topic,
                          const std::string &detail);

    eventpp::EventQueue<std::string, void(const EventPayload &)> queue_; ///< 底层优先队列
    std::atomic<bool> running_;   ///< 后台线程是否继续运行
    std::atomic<bool> paused_;    ///< true 时只入队不派发
    std::atomic<int> isolatedListenerFaults_; ///< 已隔离的监听器异常次数
    std::atomic<int> typeMismatchCount_;      ///< 主题上类型对不上的次数
    mutable std::mutex faultMu_;              ///< 保护最近一次故障说明
    std::string lastListenerFault_;           ///< 最近一次异常说明
    std::string lastTypeMismatch_;            ///< 最近一次类型不一致说明
    std::mutex typeMu_;                       ///< 保护主题上的订阅类型表
    std::map<std::string, std::map<std::type_index, int>> topicTypeCounts_;
    std::map<unsigned long long, std::pair<std::string, std::type_index>> handleType_;
    struct OwnedSub {
        std::string topic;
        std::string owner;
        Handle handle;
    };
    std::vector<OwnedSub> owners_;
    std::set<std::string> reportedTypeMismatch_; ///< 已经打过日志的主题和类型组合
    std::mutex dispatchMu_;             ///< 保护 dispatchDepth_，并和 dispatchCv_ 配套
    std::condition_variable dispatchCv_; ///< 暂停期间睡觉；回调结束时叫醒 waitIdle
    int dispatchDepth_;                 ///< 1 表示后台线程正在执行回调
    std::thread worker_;                ///< 异步处理事件的工作线程
    std::atomic<int> subscriptions_;    ///< 尚未退订的订阅数
};

}  // namespace simfw
