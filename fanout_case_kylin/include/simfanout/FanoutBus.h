#pragma once

/**
 * @file FanoutBus.h
 * @brief 只做订阅和发布的总线。
 *
 * 主题用整数编号。发布只把序号交给该主题上的订阅回调，不带业务数据。
 * publish 入队后立即返回。回调在总线自己的工作线程上按登记顺序执行。
 */

#include "simfanout/Export.h"

namespace simfanout {

/** @brief 订阅回调。user 是订阅时传入的指针，seq 是这次发布的序号。 */
typedef void (*Handler)(void *user, int seq);

class SIMFANOUT_API Bus {
public:
    Bus(void);
    ~Bus(void);

    Bus(const Bus &) = delete;
    Bus &operator=(const Bus &) = delete;

    /**
     * @brief 在指定主题上登记一个回调。
     * @param topic 主题编号，从 0 开始。没有这个主题时会补上。
     */
    void subscribe(int topic, Handler handler, void *user);

    /**
     * @brief 向指定主题发布一个序号。调用方不等待回调。
     * @return 主题存在且已入队时返回 true。
     */
    bool publish(int topic, int seq);

    /** @brief 等到已经入队的发布都派发完。 */
    void waitIdle(void);

    /** @brief 当前已登记的订阅条数。 */
    int subscriptionCount(void) const;

private:
    struct Impl;
    Impl *impl_;
};

}  // namespace simfanout
