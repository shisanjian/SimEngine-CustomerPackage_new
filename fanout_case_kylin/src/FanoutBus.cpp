/**
 * @file FanoutBus.cpp
 * @brief 最简发布订阅：入队、一条工作线程、按主题顺序调用回调。
 */

#include "simfanout/FanoutBus.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

namespace simfanout {

struct Bus::Impl {
    struct Sub {
        Handler handler;
        void *user;
    };

    struct Topic {
        std::vector<Sub> subs;
    };

    struct Event {
        int topic;
        int seq;
    };

    std::vector<Topic> topics;
    mutable std::mutex subMu;

    static const unsigned kCap = 65536;
    Event ring[kCap];
    unsigned head;
    unsigned tail;
    std::mutex queueMu;
    std::condition_variable queueCv;

    std::atomic<bool> running;
    std::atomic<int> pending;
    std::mutex idleMu;
    std::condition_variable idleCv;
    std::thread worker;

    Impl(void) : head(0), tail(0), running(true), pending(0) {
        topics.reserve(256);
        worker = std::thread(&Impl::loop, this);
    }

    ~Impl(void) {
        running.store(false);
        queueCv.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
    }

    bool empty(void) const { return head == tail; }

    bool push(const Event &event) {
        const unsigned next = (tail + 1U) % kCap;
        if (next == head) {
            return false;
        }
        ring[tail] = event;
        tail = next;
        return true;
    }

    bool pop(Event *event) {
        if (head == tail) {
            return false;
        }
        *event = ring[head];
        head = (head + 1U) % kCap;
        return true;
    }

    void dispatch(const Event &event) {
        Sub local[64];
        int count = 0;
        const Sub *heap = nullptr;
        std::vector<Sub> overflow;
        {
            std::lock_guard<std::mutex> lock(subMu);
            if ((event.topic < 0) || (event.topic >= static_cast<int>(topics.size()))) {
                return;
            }
            const std::vector<Sub> &subs = topics[static_cast<std::size_t>(event.topic)].subs;
            count = static_cast<int>(subs.size());
            if (count <= 64) {
                for (int i = 0; i < count; ++i) {
                    local[i] = subs[static_cast<std::size_t>(i)];
                }
            } else {
                overflow = subs;
                heap = overflow.data();
            }
        }
        const Sub *list = heap ? heap : local;
        for (int i = 0; i < count; ++i) {
            if (list[i].handler) {
                list[i].handler(list[i].user, event.seq);
            }
        }
    }

    void loop(void) {
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#else
        sched_param param;
        param.sched_priority = sched_get_priority_max(SCHED_FIFO);
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);
#endif
        while (running.load(std::memory_order_relaxed)) {
            Event event;
            bool got = false;
            {
                std::lock_guard<std::mutex> lock(queueMu);
                got = pop(&event);
            }
            if (got) {
                dispatch(event);
                if (pending.fetch_sub(1) == 1) {
                    std::lock_guard<std::mutex> lock(idleMu);
                    idleCv.notify_all();
                }
                continue;
            }

            // 发布间隔大约 200 微秒。空队列时先空转 2 毫秒，测试期间工作线程不用每次都睡下去再被叫醒。
            const std::chrono::steady_clock::time_point spinUntil =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
            bool arrived = false;
            while (std::chrono::steady_clock::now() < spinUntil) {
                {
                    std::lock_guard<std::mutex> lock(queueMu);
                    if (!(empty())) {
                        arrived = true;
                        break;
                    }
                }
                if (!(running.load(std::memory_order_relaxed))) {
                    break;
                }
#if defined(_WIN32)
                YieldProcessor();
#elif defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#elif defined(__aarch64__)
                __asm__ __volatile__("yield");
#else
                std::this_thread::yield();
#endif
            }
            if (arrived) {
                continue;
            }

            std::unique_lock<std::mutex> lock(queueMu);
            queueCv.wait_for(lock, std::chrono::milliseconds(1),
                             [this](void) { return !(running.load()) || !(empty()); });
        }

        while (1) {
            Event event;
            {
                std::lock_guard<std::mutex> lock(queueMu);
                if (!(pop(&event))) {
                    break;
                }
            }
            dispatch(event);
            pending.fetch_sub(1);
        }
        idleCv.notify_all();
    }
};

Bus::Bus(void) : impl_(new Impl()) {}

Bus::~Bus(void) {
    delete impl_;
    impl_ = nullptr;
}

void Bus::subscribe(int topic, Handler handler, void *user) {
    if ((topic < 0) || (!(handler))) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->subMu);
    if (topic >= static_cast<int>(impl_->topics.size())) {
        impl_->topics.resize(static_cast<std::size_t>(topic) + 1);
    }
    Impl::Sub sub;
    sub.handler = handler;
    sub.user = user;
    impl_->topics[static_cast<std::size_t>(topic)].subs.push_back(sub);
}

bool Bus::publish(int topic, int seq) {
    {
        std::lock_guard<std::mutex> lock(impl_->subMu);
        if ((topic < 0) || (topic >= static_cast<int>(impl_->topics.size()))) {
            return false;
        }
    }
    Impl::Event event;
    event.topic = topic;
    event.seq = seq;
    {
        std::lock_guard<std::mutex> lock(impl_->queueMu);
        if (!(impl_->push(event))) {
            return false;
        }
        impl_->pending.fetch_add(1);
    }
    impl_->queueCv.notify_one();
    return true;
}

void Bus::waitIdle(void) {
    std::unique_lock<std::mutex> lock(impl_->idleMu);
    impl_->idleCv.wait(lock, [this](void) { return impl_->pending.load() == 0; });
}

int Bus::subscriptionCount(void) const {
    std::lock_guard<std::mutex> lock(impl_->subMu);
    int count = 0;
    for (std::size_t i = 0; i < impl_->topics.size(); ++i) {
        count += static_cast<int>(impl_->topics[i].subs.size());
    }
    return count;
}

}  // namespace simfanout
