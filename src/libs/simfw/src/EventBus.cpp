/**
 * @file EventBus.cpp
 * @brief 事件总线实现：后台线程按优先级异步处理队列。
 */

#include "simfw/EventBus.h"

#include "simlogger/PerfStats.h"
#include "simlogger/SimLogger.h"

namespace simfw {

EventBus::EventBus()
    : running_(true), paused_(false), isolatedListenerFaults_(0), dispatchDepth_(0) {
    worker_ = std::thread(&EventBus::workerLoop, this);
}

EventBus::~EventBus() {
    running_.store(false);
    paused_.store(false);
    dispatchCv_.notify_all();
    // 唤醒可能卡在 waitFor 上的工作线程
    queue_.enqueue(std::string(), EventPayload());
    if (worker_.joinable()) {
        worker_.join();
    }
    while (queue_.processOne()) {                 // 析构前排空时同步把队列深度减回去
        simlogger::PerfStats::noteBusDequeued();
    }
}

void EventBus::pauseDispatch() {
    paused_.store(true);
    dispatchCv_.notify_all();
}

void EventBus::waitIdle() {
    std::unique_lock<std::mutex> lock(dispatchMu_);
    paused_.store(true);
    dispatchCv_.notify_all();
    dispatchCv_.wait(lock, [this]() { return dispatchDepth_ == 0; });
}

void EventBus::resumeDispatch() {
    paused_.store(false);
    dispatchCv_.notify_all();
}

int EventBus::isolatedListenerFaults() const {
    return isolatedListenerFaults_.load();
}

std::string EventBus::lastListenerFault() const {
    std::lock_guard<std::mutex> lock(faultMu_);
    return lastListenerFault_;
}

void EventBus::noteListenerFault(const std::string &topic, const std::string &reason) {
    isolatedListenerFaults_.fetch_add(1);
    simlogger::PerfStats::noteListenerIsolated();  // 和本总线自己的计数分开，快照里也能看到
    {
        std::lock_guard<std::mutex> lock(faultMu_);
        lastListenerFault_ = reason;
    }
    SIM_ERROR(simlogger::LogCategory::Event)
        << "EventBus 监听器异常已隔离 topic=" << topic << " 原因=" << reason;
}

void EventBus::workerLoop() {
    while (running_.load()) {
        if (paused_.load()) {
            std::unique_lock<std::mutex> lock(dispatchMu_);
            dispatchCv_.wait_for(lock, std::chrono::milliseconds(50),
                                 [this]() { return !paused_.load() || !running_.load(); });
            continue;
        }
        if (!queue_.waitFor(std::chrono::milliseconds(50))) {
            continue;
        }
        // 和 waitIdle 用同一把锁判断：暂停已经生效时不再进入回调。
        bool take = false;
        {
            std::lock_guard<std::mutex> lock(dispatchMu_);
            if (!paused_.load() && running_.load()) {
                dispatchDepth_ = 1;
                take = true;
            }
        }
        if (!take) {
            continue;
        }
        while (queue_.processOne()) {              // 一条一条派发，方便把队列深度减一
            simlogger::PerfStats::noteBusDequeued();
        }
        {
            std::lock_guard<std::mutex> lock(dispatchMu_);
            dispatchDepth_ = 0;
            dispatchCv_.notify_all();
        }
    }
    while (queue_.processOne()) {
        simlogger::PerfStats::noteBusDequeued();
    }
}

}  // namespace simfw
