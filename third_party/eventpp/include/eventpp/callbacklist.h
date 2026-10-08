#pragma once

/**
 * 精简版 eventpp::CallbackList（兼容上游 Apache-2.0 API 子集）。
 * 上游：https://github.com/wqking/eventpp
 */

#include <functional>
#include <list>
#include <mutex>

namespace eventpp {

/** @brief 回调句柄：用递增 id 标识一次 append 注册。 */
struct CounterAllocatorHandle {
    unsigned long long id; ///< 句柄唯一编号，0 表示无效/默认
    /** @brief 默认构造为无效句柄（id=0）。 */
    CounterAllocatorHandle() : id(0) {}
    /** @brief 用指定编号构造句柄。 */
    explicit CounterAllocatorHandle(unsigned long long v) : id(v) {}
    /** @brief 比较两个句柄是否相等。 */
    bool operator==(const CounterAllocatorHandle &o) const { return id == o.id; }
    /** @brief 比较两个句柄是否不等。 */
    bool operator!=(const CounterAllocatorHandle &o) const { return id != o.id; }
};

template <typename Prototype, typename Policies = void>
class CallbackList;

/**
 * @brief 线程安全的回调列表：支持追加、移除与快照式触发。
 */
template <typename... Args, typename Policies>
class CallbackList<void(Args...), Policies> {
public:
    typedef CounterAllocatorHandle Handle;          ///< 回调注册句柄类型
    typedef std::function<void(Args...)> Callback;  ///< 回调函数类型

    /** @brief 构造空列表，下一个句柄编号从 1 开始。 */
    CallbackList() : nextId_(1) {}

    /** @brief 拷贝构造：加锁复制对方的回调列表与编号。 */
    CallbackList(const CallbackList &other) {
        std::lock_guard<std::mutex> lock(other.mu_);
        items_ = other.items_;
        nextId_ = other.nextId_;
    }

    /** @brief 拷贝赋值：加锁复制对方状态到本对象。 */
    CallbackList &operator=(const CallbackList &other) {
        if (this == &other) {
            return *this;
        }
        std::list<Item> copy;
        unsigned long long nid = 1;
        {
            std::lock_guard<std::mutex> lock(other.mu_);
            copy = other.items_;
            nid = other.nextId_;
        }
        std::lock_guard<std::mutex> lock(mu_);
        items_.swap(copy);
        nextId_ = nid;
        return *this;
    }

    /** @brief 追加回调并返回可用于移除的句柄。 */
    Handle append(const Callback &cb) {
        std::lock_guard<std::mutex> lock(mu_);
        Handle h(nextId_++);
        items_.push_back(Item(h, cb));
        return h;
    }

    /** @brief 按句柄移除回调，成功返回 true。 */
    bool remove(const Handle &handle) {
        std::lock_guard<std::mutex> lock(mu_);
        for (typename std::list<Item>::iterator it = items_.begin(); it != items_.end();
             ++it) {
            if (it->handle == handle) {
                items_.erase(it);
                return true;
            }
        }
        return false;
    }

    /** @brief 快照当前列表并依次调用全部回调。 */
    void operator()(Args... args) const {
        std::list<Item> snapshot;
        {
            std::lock_guard<std::mutex> lock(mu_);
            snapshot = items_;
        }
        for (typename std::list<Item>::const_iterator it = snapshot.begin();
             it != snapshot.end(); ++it) {
            if (it->callback) {
                it->callback(args...);
            }
        }
    }

    /** @brief 判断回调列表是否为空。 */
    bool empty() const {
        std::lock_guard<std::mutex> lock(mu_);
        return items_.empty();
    }

private:
    /** @brief 单条注册项：句柄 + 回调。 */
    struct Item {
        Handle handle;     ///< 本项对应的注册句柄
        Callback callback; ///< 本项保存的回调函数
        /** @brief 默认构造空项。 */
        Item() {}
        /** @brief 用句柄与回调构造注册项。 */
        Item(Handle h, const Callback &cb) : handle(h), callback(cb) {}
    };

    mutable std::mutex mu_;           ///< 保护 items_/nextId_ 的互斥锁
    std::list<Item> items_;           ///< 已注册回调链表
    unsigned long long nextId_;       ///< 下一个可分配的句柄编号
};

}  // namespace eventpp
