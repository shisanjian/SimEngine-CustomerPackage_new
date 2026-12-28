/**
 * @file EngineContext.cpp
 * @brief 进程内唯一的停止/暂停/时钟提示标志（必须编进 simengine.dll）。
 */

#include "engine/EngineContext.h"

namespace simengine {

std::atomic<bool> &engineStopRequested(void) {
    static std::atomic<bool> flag{false};
    return flag;
}

std::atomic<bool> &enginePauseRequested(void) {
    static std::atomic<bool> flag{false};
    return flag;
}

void requestEngineStop(void) {
    engineStopRequested().store(true);
}

void clearEngineStopRequest(void) {
    engineStopRequested().store(false);
}

bool isEngineStopRequested(void) {
    return engineStopRequested().load();
}

void requestEnginePause(void) {
    enginePauseRequested().store(true);
}

void clearEnginePauseRequest(void) {
    enginePauseRequested().store(false);
}

bool isEnginePauseRequested(void) {
    return enginePauseRequested().load();
}

std::atomic<bool> &engineHoldAtStart(void) {
    static std::atomic<bool> flag{false};
    return flag;
}

void requestEngineHoldAtStart(void) {
    engineHoldAtStart().store(true);
}

void clearEngineHoldAtStart(void) {
    engineHoldAtStart().store(false);
}

bool consumeEngineHoldAtStart(void) {
    return engineHoldAtStart().exchange(false);
}

std::atomic<bool> &engineFlushRequested(void) {
    static std::atomic<bool> flag{false};
    return flag;
}

void requestEngineFlush(void) {
    engineFlushRequested().store(true);
}

void clearEngineFlushRequest(void) {
    engineFlushRequested().store(false);
}

bool isEngineFlushRequested(void) {
    return engineFlushRequested().load();
}

std::atomic<int> &engineClockModeNow(void) {
    static std::atomic<int> v{static_cast<int>(ClockMode::Logical)};
    return v;
}

std::atomic<double> &engineRealtimeScaleNow(void) {
    static std::atomic<double> v{1.0};
    return v;
}

void publishEngineClockHint(ClockMode mode, double realtimeScale) {
    engineClockModeNow().store(static_cast<int>(mode));
    engineRealtimeScaleNow().store(realtimeScale > 0.0 ? realtimeScale : 1.0);
}

}  // namespace simengine
