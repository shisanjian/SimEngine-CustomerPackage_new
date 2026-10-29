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
 *
 * 优先级：数值越小越先派发（与 cMessage::setSchedulingPriority 相同）。
 * 未指定则为 EventPriority::Normal(0)。同优先级保持 FIFO。
 * 比较发生在「队列里同时积压」的事件之间；若工作线程已把先到的 Normal
 * 处理完，后到的 Urgent 无法插到已经完成的回调前面。需要先积压再按
 * 优先级弹出时，用 pauseDispatch / resumeDispatch。
 */

#include "simfw/Export.h"

#include "simapi/EventPriority.h"
#include "simlogger/PerfStats.h"  // publish 时计入总线队列深度

#include "eventpp/eventqueue.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <typeinfo>
#include <utility>

namespace simfw {

/** @brief 事件队列中传递的类型擦除载荷。 */
struct EventPayload {
    std::shared_ptr<const void> data; ///< 指向具体事件对象的共享指针
    const std::type_info *type;       ///< 事件的运行时类型信息

    /** @brief 默认构造空载荷。 */
    EventPayload() : type(0) {}
    /** @brief 用数据指针与类型信息构造载荷。 */
    EventPayload(std::shared_ptr<const void> d, const std::type_info *t)
        : data(std::move(d)), type(t) {}
};

/** @brief 取事件类型 T 的默认主题名（调用 T::topic()）。 */
template <typename T>
inline const char *eventTopic() {
    return T::topic();
}

class SIMFW_API EventBus {
public:
    /** @brief 订阅句柄类型，用于取消订阅。 */
    typedef eventpp::EventQueue<std::string, void(const EventPayload &)>::Handle Handle;

    /** @brief 构造并启动后台处理线程。 */
    EventBus();
    /** @brief 停止后台线程并排空队列。 */
    ~EventBus();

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
        return queue_.appendListener(
            topic, [this, topic, callback](const EventPayload &payload) {
                if (!callback || !payload.data || !payload.type) {
                    return;
                }
                if (*payload.type != typeid(T)) {
                    return;
                }
                try {
                    callback(*static_cast<const T *>(payload.data.get()));
                } catch (const std::exception &ex) {
                    noteListenerFault(topic, ex.what());
                } catch (...) {
                    noteListenerFault(topic, "non-std exception");
                }
            });
    }

    /** @brief 按 T::topic() 订阅类型为 T 的事件。 */
    template <typename T>
    Handle subscribe(std::function<void(const T &)> callback) {
        return subscribe<T>(std::string(eventTopic<T>()), std::move(callback));
    }

    /** @brief 按主题与句柄取消订阅。 */
    bool unsubscribe(const std::string &topic, const Handle &handle) {
        return queue_.removeListener(topic, handle);
    }

    /** @brief 立即处理队列中已入队的全部事件。调用方线程同步执行回调。 */
    void flush() { queue_.process(); }

    /**
     * @brief 暂停派发：publish 仍入队，后台线程不再 process。
     *
     * 用于一次塞入多条不同优先级事件后再按优先级弹出。
     * 未 pause 时，工作线程可能在下一条 publish 之前就把队头处理掉。
     * 本函数不等待正在执行的回调；要等它返回用 waitIdle()。
     */
    void pauseDispatch();

    /**
     * @brief 让后台线程不再取新事件，并等到它手里正在执行的回调返回。
     *
     * 已经入队、还没开始的事件留在队列里。卸载插件前先调用本函数，再 flush()，
     * 这样回调不会和 onUnload / delete 叠在一起。函数返回时后台派发仍是暂停的，
     * 用完后要 resumeDispatch()。不要在总线回调里调用，否则会等自己返回。
     */
    void waitIdle();

    /** @brief 恢复派发；已积压的事件按优先级立即开始处理。 */
    void resumeDispatch();

    /** @brief 本总线已隔离的监听器异常次数。抛错的订阅仍然保留。 */
    int isolatedListenerFaults() const;
    /** @brief 最近一次被隔离的异常说明；没有则空串。 */
    std::string lastListenerFault() const;

private:
    /** @brief 后台线程循环：等待并处理事件队列。 */
    void workerLoop();
    /** @brief 记下一次监听器故障并写日志。由 subscribe 的包装层调用。 */
    void noteListenerFault(const std::string &topic, const std::string &reason);

    eventpp::EventQueue<std::string, void(const EventPayload &)> queue_; ///< 底层优先队列
    std::atomic<bool> running_;   ///< 后台线程是否继续运行
    std::atomic<bool> paused_;    ///< true 时只入队不派发
    std::atomic<int> isolatedListenerFaults_; ///< 已隔离的监听器异常次数
    mutable std::mutex faultMu_;              ///< 保护 lastListenerFault_
    std::string lastListenerFault_;           ///< 最近一次异常说明
    std::mutex dispatchMu_;             ///< 保护 dispatchDepth_，并和 dispatchCv_ 配套
    std::condition_variable dispatchCv_; ///< 暂停期间睡觉；回调结束时叫醒 waitIdle
    int dispatchDepth_;                 ///< 1 表示后台线程正在执行回调
    std::thread worker_;                ///< 异步处理事件的工作线程
};

}  // namespace simfw
