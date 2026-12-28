/**
 * @file ActivityGate.cpp
 * @brief 仿真与回放的互斥实现。锁只保护一个枚举，不在锁里跑仿真。
 */

#include "simfw/ActivityGate.h"

#include <mutex>

namespace simfw {
namespace {

std::mutex g_mu;                              // 保护 g_current 的读改写
Activity g_current = Activity::Idle;          // 进程启动时两边都没占用

}  // namespace

bool ActivityGate::tryAcquire(Activity activity) {
    if (activity == Activity::Idle) {         // 空闲不是一种可以“占用”的活动
        return false;
    }
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_current != Activity::Idle) {        // 仿真或回放已经占着
        return false;
    }
    g_current = activity;                     // 记下是谁占的，release 时要核对
    return true;
}

void ActivityGate::release(Activity activity) {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_current == activity) {              // 不是自己占的就不能清
        g_current = Activity::Idle;
    }
}

Activity ActivityGate::current(void) {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_current;
}

}  // namespace simfw
