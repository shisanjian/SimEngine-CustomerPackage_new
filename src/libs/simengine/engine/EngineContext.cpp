/**
 * @file EngineContext.cpp
 * @brief 进程内唯一的停止/暂停/时钟提示标志（必须编进 simengine.dll）。
 */

#include "engine/EngineContext.h"

namespace simengine {

std::atomic<bool> &engineStopRequested() {
    static std::atomic<bool> flag{false};
    return flag;
}

std::atomic<bool> &enginePauseRequested() {
    static std::atomic<bool> flag{false};
    return flag;
}

void requestEngineStop() {
    engineStopRequested().store(true);
}

void clearEngineStopRequest() {
    engineStopRequested().store(false);
}

bool isEngineStopRequested() {
    return engineStopRequested().load();
}

void requestEnginePause() {
    enginePauseRequested().store(true);
}

void clearEnginePauseRequest() {
    enginePauseRequested().store(false);
}

bool isEnginePauseRequested() {
    return enginePauseRequested().load();
}

std::atomic<bool> &engineHoldAtStart() {
    static std::atomic<bool> flag{false};
    return flag;
}

void requestEngineHoldAtStart() {
    engineHoldAtStart().store(true);
}

void clearEngineHoldAtStart() {
    engineHoldAtStart().store(false);
}

bool consumeEngineHoldAtStart() {
    return engineHoldAtStart().exchange(false);
}

std::atomic<bool> &engineFlushRequested() {
    static std::atomic<bool> flag{false};
    return flag;
}

void requestEngineFlush() {
    engineFlushRequested().store(true);
}

void clearEngineFlushRequest() {
    engineFlushRequested().store(false);
}

bool isEngineFlushRequested() {
    return engineFlushRequested().load();
}

std::atomic<int> &engineClockModeNow() {
    static std::atomic<int> v{static_cast<int>(ClockMode::Logical)};
    return v;
}

std::atomic<double> &engineRealtimeScaleNow() {
    static std::atomic<double> v{1.0};
    return v;
}

void publishEngineClockHint(ClockMode mode, double realtimeScale) {
    engineClockModeNow().store(static_cast<int>(mode));
    engineRealtimeScaleNow().store(realtimeScale > 0.0 ? realtimeScale : 1.0);
}

}  // namespace simengine
