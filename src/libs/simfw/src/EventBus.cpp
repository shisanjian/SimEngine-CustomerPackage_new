/**
 * @file EventBus.cpp
 * @brief 事件总线实现：后台线程按优先级异步处理队列。
 */

#include "simfw/EventBus.h"

#include "simlogger/PerfStats.h"
#include "simlogger/SimLogger.h"

#include <cstdlib>
#include <cxxabi.h>
#include <pthread.h>
#include <vector>

namespace simfw {
namespace {

pthread_key_t g_pluginKey;
pthread_once_t g_pluginKeyOnce = PTHREAD_ONCE_INIT;

void destroyPluginSlot(void *pointer) {
    std::string *doomed = static_cast<std::string *>(pointer);
    delete doomed;
    doomed = nullptr;
}

void createPluginKey(void) {
    pthread_key_create(&g_pluginKey, destroyPluginSlot);
}

std::string &activePluginSlot(void) {
    // 不用 thread_local std::string。MinGW 的模拟线程局部存储会引用一个没有定义的符号，Debug 下动态库链接失败。
    pthread_once(&g_pluginKeyOnce, createPluginKey);
    std::string *slot = static_cast<std::string *>(pthread_getspecific(g_pluginKey));
    if (!(slot)) {
        slot = new std::string();
        pthread_setspecific(g_pluginKey, slot);
    }
    return *slot;
}

}  // namespace

std::string activePlugin(void) {
    return activePluginSlot();
}

void setActivePlugin(const std::string &pluginId) {
    activePluginSlot() = pluginId;
}

PluginActivation::PluginActivation(const std::string &pluginId) : previous_(activePluginSlot()) {
    activePluginSlot() = pluginId;
}

PluginActivation::~PluginActivation(void) {
    activePluginSlot() = previous_;
}

}  // namespace simfw

namespace simfw {

namespace {

std::string demangleType(const char *mangled) {
    if (!(mangled)) {
        return std::string();
    }
    int status = 0;
    char *text = abi::__cxa_demangle(mangled, 0, 0, &status);
    if ((status == 0) && (text)) {
        std::string name(text);
        std::free(text);
        return name;
    }
    return std::string(mangled);
}

}  // namespace

EventBus::EventBus(void)
    : running_(true), paused_(false), isolatedListenerFaults_(0), typeMismatchCount_(0),
      dispatchDepth_(0), subscriptions_(0) {
    worker_ = std::thread(&EventBus::workerLoop, this);
}

EventBus::~EventBus(void) {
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

void EventBus::pauseDispatch(void) {
    paused_.store(true);
    dispatchCv_.notify_all();
}

void EventBus::waitIdle(void) {
    waitIdleFor(-1);
}

bool EventBus::waitIdleFor(int timeoutMs) {
    std::unique_lock<std::mutex> lock(dispatchMu_);
    paused_.store(true);
    dispatchCv_.notify_all();
    if (timeoutMs < 0) {
        dispatchCv_.wait(lock, [this](void) { return dispatchDepth_ == 0; });
        return true;
    }
    return dispatchCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                [this](void) { return dispatchDepth_ == 0; });
}

void EventBus::resumeDispatch(void) {
    paused_.store(false);
    dispatchCv_.notify_all();
}

int EventBus::isolatedListenerFaults(void) const {
    return isolatedListenerFaults_.load();
}

std::string EventBus::lastListenerFault(void) const {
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

int EventBus::typeMismatchCount(void) const {
    return typeMismatchCount_.load();
}

std::string EventBus::lastTypeMismatch(void) const {
    std::lock_guard<std::mutex> lock(faultMu_);
    return lastTypeMismatch_;
}

void EventBus::noteTypeMismatch(const std::string &key, const std::string &topic,
                                const std::string &detail) {
    typeMismatchCount_.fetch_add(1);
    bool first = false;
    {
        std::lock_guard<std::mutex> lock(faultMu_);
        lastTypeMismatch_ = detail;
        first = reportedTypeMismatch_.insert(key).second;
    }
    if (!(first)) {
        return;
    }
    SIM_ERROR(simlogger::LogCategory::Event)
        << "EventBus 主题类型不一致 topic=" << topic << " " << detail;
}

void EventBus::rememberSubscriber(const std::string &topic, const std::type_info &type,
                                  unsigned long long handleId) {
    const std::type_index index(type);
    const std::string name = demangleType(type.name());
    std::vector<std::string> conflicts;
    {
        std::lock_guard<std::mutex> lock(typeMu_);
        std::map<std::type_index, int> &counts = topicTypeCounts_[topic];
        for (std::map<std::type_index, int>::const_iterator it = counts.begin();
             it != counts.end(); ++it) {
            if ((it->second > 0) && (it->first != index)) {
                conflicts.push_back(demangleType(it->first.name()));
            }
        }
        counts[index] += 1;
        std::pair<std::map<unsigned long long, std::pair<std::string, std::type_index>>::iterator, bool>
            inserted = handleType_.insert(std::make_pair(handleId, std::make_pair(topic, index)));
        if (!(inserted.second)) {
            inserted.first->second = std::make_pair(topic, index);
        }
    }
    for (std::size_t i = 0; i < conflicts.size(); ++i) {
        noteTypeMismatch(topic + "\nsub\n" + conflicts[i] + "\n" + name, topic,
                         "已有类型=" + conflicts[i] + " 新订阅类型=" + name);
    }
}

void EventBus::trackOwner(const std::string &topic, Handle handle, const std::string &owner) {
    std::lock_guard<std::mutex> lock(typeMu_);
    OwnedSub row;
    row.topic = topic;
    row.owner = owner;
    row.handle = handle;
    owners_.push_back(row);
}

void EventBus::forgetOwner(unsigned long long handleId) {
    std::lock_guard<std::mutex> lock(typeMu_);
    for (std::size_t i = 0; i < owners_.size(); ++i) {
        if (owners_[i].handle.id == handleId) {
            owners_.erase(owners_.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }
}

int EventBus::unsubscribePlugin(const std::string &pluginId) {
    if (pluginId.empty()) {
        return 0;
    }
    std::vector<OwnedSub> found;
    {
        std::lock_guard<std::mutex> lock(typeMu_);
        for (std::size_t i = 0; i < owners_.size(); ++i) {
            if (owners_[i].owner == pluginId) {
                found.push_back(owners_[i]);
            }
        }
    }
    int removed = 0;
    for (std::size_t i = 0; i < found.size(); ++i) {
        if (unsubscribe(found[i].topic, found[i].handle)) {
            ++removed;
        }
    }
    return removed;
}

void EventBus::forgetSubscriber(unsigned long long handleId) {
    std::lock_guard<std::mutex> lock(typeMu_);
    std::map<unsigned long long, std::pair<std::string, std::type_index>>::iterator it =
        handleType_.find(handleId);
    if (it == handleType_.end()) {
        return;
    }
    const std::string topic = it->second.first;
    const std::type_index index = it->second.second;
    handleType_.erase(it);
    std::map<std::string, std::map<std::type_index, int>>::iterator topicIt =
        topicTypeCounts_.find(topic);
    if (topicIt == topicTypeCounts_.end()) {
        return;
    }
    std::map<std::type_index, int>::iterator countIt = topicIt->second.find(index);
    if (countIt == topicIt->second.end()) {
        return;
    }
    countIt->second -= 1;
    if (countIt->second <= 0) {
        topicIt->second.erase(countIt);
    }
    if (topicIt->second.empty()) {
        topicTypeCounts_.erase(topicIt);
    }
}

void EventBus::checkPublishType(const std::string &topic, const std::type_info &type) {
    const std::type_index index(type);
    const std::string name = demangleType(type.name());
    std::vector<std::string> conflicts;
    {
        std::lock_guard<std::mutex> lock(typeMu_);
        std::map<std::string, std::map<std::type_index, int>>::const_iterator topicIt =
            topicTypeCounts_.find(topic);
        if (topicIt == topicTypeCounts_.end()) {
            return;
        }
        for (std::map<std::type_index, int>::const_iterator it = topicIt->second.begin();
             it != topicIt->second.end(); ++it) {
            if ((it->second > 0) && (it->first != index)) {
                conflicts.push_back(demangleType(it->first.name()));
            }
        }
    }
    for (std::size_t i = 0; i < conflicts.size(); ++i) {
        noteTypeMismatch(topic + "\npub\n" + name + "\n" + conflicts[i], topic,
                         "发布类型=" + name + " 订阅类型=" + conflicts[i]);
    }
}

void EventBus::workerLoop(void) {
    while (running_.load()) {
        if (paused_.load()) {
            std::unique_lock<std::mutex> lock(dispatchMu_);
            dispatchCv_.wait_for(lock, std::chrono::milliseconds(50),
                                 [this](void) { return !(paused_.load()) || !(running_.load()); });
            continue;
        }
        if (!(queue_.waitFor(std::chrono::milliseconds(50)))) {
            continue;
        }
        // 和 waitIdle 用同一把锁判断：暂停已经生效时不再进入回调。
        bool take = false;
        {
            std::lock_guard<std::mutex> lock(dispatchMu_);
            if ((!(paused_.load())) && (running_.load())) {
                dispatchDepth_ = 1;
                take = true;
            }
        }
        if (!(take)) {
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
