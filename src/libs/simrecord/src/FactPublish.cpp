/**
 * @file FactPublish.cpp
 * @brief 保存模型发布仿真事实时使用的事件总线指针。
 */

#include "simrecord/FactPublish.h"

#include <atomic>

namespace simrecord {
namespace {

std::atomic<simfw::EventBus *> g_factBus(nullptr);

}  // namespace

void bindFactBus(simfw::EventBus *bus) {
    g_factBus.store(bus);
}

simfw::EventBus *factBus(void) {
    return g_factBus.load();
}

}  // namespace simrecord
