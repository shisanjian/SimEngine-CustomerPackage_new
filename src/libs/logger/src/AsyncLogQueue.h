#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file AsyncLogQueue.h
 * @brief 多生产者 / 单消费者 LogRecord 队列。业务线程 push 后立即返回，写线程 pop 阻塞取出。
 *
 * 这是“仿真线程不写盘”的关键：热路径只锁队列、拷贝一条记录、notify 写线程。
 */

#include "simlogger/LogConfig.h"  // LogOverflowPolicy：队列满时的策略
#include "simlogger/LogRecord.h"  // 队列元素类型

#include <condition_variable>  // 空/满时等待与唤醒
#include <cstddef>             // std::size_t 容量
#include <deque>               // 两端弹出：DropOldest 从队头丢
#include <mutex>               // 保护 queue_ / running_

namespace simlogger {

/** @brief 多生产者 / 单消费者 LogRecord 队列。业务线程 push 后立即返回。 */
class AsyncLogQueue {
public:
    /**
     * @brief capacity 为 0 时内部改成 1024
     */
    explicit AsyncLogQueue(std::size_t capacity, LogOverflowPolicy policy);
    /**
     * @brief 析构时 stop，唤醒所有等待者
     */
    ~AsyncLogQueue(void);

    /**
     * @brief 入队；mustKeep=true 表示 ERROR/FATAL，尽量不丢
     */
    bool push(LogRecord record, bool mustKeep);
    /**
     * @brief 写线程取一条；超时返回 false，out 必须非空
     */
    bool pop(LogRecord *out, int timeoutMs);
    /**
     * @brief 仅唤醒等待者，不改 running_
     */
    void wake(void);
    /**
     * @brief running_=false 并唤醒，准备退出写线程
     */
    void stop(void);
    /**
     * @brief 写线程退出前判断是否还有残留
     */
    bool empty(void) const;
    /**
     * @brief 当前排队条数（诊断用）
     */
    std::size_t size(void) const;

private:
    /**
     * @brief 禁止拷贝：条件变量和互斥锁不能复制
     */
    AsyncLogQueue(const AsyncLogQueue &);
    /**
     * @brief 禁止赋值
     */
    AsyncLogQueue &operator=(const AsyncLogQueue &);

    /**
     * @brief 已持锁时丢掉队头最旧一条；空队列返回 false
     */
    bool dropOneUnlocked(void);

    std::size_t capacity_;          // 最大排队条数
    LogOverflowPolicy policy_;      // 满时：丢新、丢旧、或短暂阻塞
    mutable std::mutex mu_;         // 保护 queue_ 与 running_；empty/size 是 const 所以 mu_ 必须 mutable
    std::condition_variable cv_;    // push 通知 pop；stop/wake 通知所有等待者
    std::deque<LogRecord> queue_;   // 实际缓冲
    bool running_;                  // false 后 push 直接失败，pop 在空队列时立刻返回
};

}  // namespace simlogger
