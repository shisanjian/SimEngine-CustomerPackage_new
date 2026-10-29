/**
 * @file EngineClockSchedulers.cpp
 * @brief 逻辑=cSequentialScheduler，实时=cRealTimeScheduler（Windows 自算安全 QPC）。
 */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef NOGDI
#define NOGDI
#endif
#endif

#include "adapter/EngineClockSchedulers.h"
#include "adapter/ModuleRuntime.h"
#include "platform/EngineInjectMessage.h"

#include "omnetpp/ccontextswitcher.h"
#include "omnetpp/cenvir.h"
#include "omnetpp/cevent.h"
#include "omnetpp/cexception.h"
#include "omnetpp/cfutureeventset.h"
#include "omnetpp/csimulation.h"
#include "omnetpp/errmsg.h"
#include "omnetpp/platdep/platmisc.h"

#if defined(_WIN32)
#include <windows.h>
#endif

using namespace omnetpp;

namespace simengine {
namespace adapter {

int64_t TunableRealTimeScheduler::monotonicUsecs() {
#if defined(_WIN32)
    static int64_t freq = 0;
    if (freq == 0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        freq = f.QuadPart;
        if (freq <= 0) {
            freq = 1;
        }
    }
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const int64_t ticks = c.QuadPart;
    const int64_t seconds = ticks / freq;
    const int64_t remainder = ticks % freq;
    return seconds * 1000000LL + remainder * 1000000LL / freq;
#else
    return opp_get_monotonic_clock_usecs();
#endif
}

void TunableRealTimeScheduler::startRun() {
    cRealTimeScheduler::startRun();
    baseTime = monotonicUsecs();
}

void TunableRealTimeScheduler::executionResumed() {
    baseTime = monotonicUsecs();
    baseTime = baseTime - toUsecs(sim->getSimTime());
}

bool TunableRealTimeScheduler::waitUntilSafe(int64_t targetTime) {
    int64_t currentTime = monotonicUsecs();
    while (targetTime - currentTime >= 200000) {
        usleep(100000);
        if (getEnvir()->idle()) {
            return false;
        }
        currentTime = monotonicUsecs();
    }
    const int64_t remaining = targetTime - currentTime;
    if (remaining > 0) {
        usleep(remaining);
    }
    return true;
}

cEvent *TunableRealTimeScheduler::takeNextEvent() {
    cEvent *event = sim->getFES()->peekFirst();
    if (!event) {
        throw cTerminationException(E_ENDEDOK);
    }

    const simtime_t eventSimtime = event->getArrivalTime();
    const int64_t targetTime = baseTime + toUsecs(eventSimtime);
    const int64_t currentTime = monotonicUsecs();
    if (targetTime > currentTime) {
        if (!waitUntilSafe(targetTime)) {
            return nullptr;
        }
    }

    cEvent *tmp = sim->getFES()->removeFirst();
    ASSERT(tmp == event);
    return event;
}

void TunableRealTimeScheduler::applyOmnetScaling(double scaling) {
    // 与官方 startRun() 相同：config 值 2 表示仿真相对墙钟快一倍
    double factorVal = scaling;
    if (factorVal != 0) {
        factorVal = 1.0 / factorVal;
    }
    factor = factorVal;
    doScaling = (factor != 0);
    if (getSimulation()) {
        executionResumed();
    }
}

EngineScheduler::EngineScheduler(EngineContext *ctx) : ctx_(ctx), flushing_(false) {}

void EngineScheduler::setSimulation(cSimulation *s) {
    cScheduler::setSimulation(s);
    sequential_.setSimulation(s);
    realtime_.setSimulation(s);
}

std::string EngineScheduler::str() const {
    switch (mode()) {
    case ClockMode::Logical:
        return "logical discrete-event scheduling";
    case ClockMode::Wall:
        return realtime_.str();
    }
    return "engine scheduler";
}

void EngineScheduler::startRun() {
    sequential_.startRun();
    if (mode() == ClockMode::Wall) {
        realtime_.beginRun();
        if (ctx_ && ctx_->realtimeScale > 0.0) {
            realtime_.applyOmnetScaling(ctx_->realtimeScale);
        }
    }
}

void EngineScheduler::endRun() {
    sequential_.endRun();
    realtime_.endRun();
}

void EngineScheduler::executionResumed() {
    if (mode() == ClockMode::Wall) {
        realtime_.executionResumed();
    }
}

cEvent *EngineScheduler::guessNextEvent() {
    return active()->guessNextEvent();
}

cEvent *EngineScheduler::takeNextEvent() {
    for (;;) {
        flushPending();
        if (isEngineStopRequested() || isEnginePauseRequested()) {
            return nullptr;
        }
        cEvent *ev = active()->takeNextEvent();
        if (ev) {
            return ev;
        }
        // Wall 的 waitUntil 被 idle() 打断：可能是暂停，也可能是新的模块操作入队
        if (hasPending()) {
            continue;
        }
        return nullptr;
    }
}

void EngineScheduler::flushPending() {
    flushing_.store(true);                                  // 队列已取走、模块还在创建时，外面仍应视为没完成
    flushInjects();
    flushModuleOps();
    clearEngineFlushRequest();
    flushing_.store(false);
}

bool EngineScheduler::moduleOpsIdle() {
    if (flushing_.load()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(injectMu_);
    return moduleOps_.empty();
}

void EngineScheduler::putBackEvent(cEvent *event) {
    active()->putBackEvent(event);
}

void EngineScheduler::onClockChanged() {
    if (mode() == ClockMode::Wall && ctx_ && ctx_->realtimeScale > 0.0) {
        realtime_.applyOmnetScaling(ctx_->realtimeScale);
    } else {
        executionResumed();
    }
}

void EngineScheduler::queueInject(PendingInject inj) {
    std::lock_guard<std::mutex> lock(injectMu_);
    injects_.push_back(std::move(inj));
    requestEngineFlush();
}

void EngineScheduler::queueModuleOp(PendingModuleOp op) {
    std::lock_guard<std::mutex> lock(injectMu_);
    moduleOps_.push_back(std::move(op));
    requestEngineFlush();
}

bool EngineScheduler::hasPending() {
    std::lock_guard<std::mutex> lock(injectMu_);
    return !injects_.empty() || !moduleOps_.empty();
}

cScheduler *EngineScheduler::active() {
    if (mode() == ClockMode::Wall) {
        return &realtime_;
    }
    return &sequential_;
}

void EngineScheduler::flushInjects() {
    std::vector<PendingInject> batch;
    {
        std::lock_guard<std::mutex> lock(injectMu_);
        batch.swap(injects_);
    }
    if (!sim) {
        return;
    }
    for (const PendingInject &inj : batch) {
        cModule *mod = sim->findModuleByPath(inj.modulePath.c_str());
        cSimpleModule *simple = dynamic_cast<cSimpleModule *>(mod);
        if (!simple && mod) {
            simple = dynamic_cast<cSimpleModule *>(mod->getSubmodule("core"));
        }
        if (!simple) {
            continue;
        }
        const simtime_t t = SimTime(inj.simTimeSec);
        const simtime_t now = sim->getSimTime();
        const simtime_t at = t < now ? now : t;
        // flush 在调度器里，默认主人是 globalOwningContext。切到目标模块再 new，
        // 报文才会归这个模块，scheduleAt 才收。
        cContextSwitcher ctx(simple);
        if (inj.withPayload) {
            models::EngineInjectMessage *msg =
                new models::EngineInjectMessage(inj.msgName.empty() ? "pluginData" : inj.msgName.c_str());
            if (inj.binary) {
                msg->setPayload(inj.typeId, inj.bytes);
            } else {
                msg->setFields(inj.fields);
            }
            simple->scheduleAt(at, msg);
        } else {
            cMessage *msg = new cMessage(inj.msgName.c_str());
            simple->scheduleAt(at, msg);
        }
    }
}

void EngineScheduler::flushModuleOps() {
    std::vector<PendingModuleOp> batch;
    {
        std::lock_guard<std::mutex> lock(injectMu_);
        batch.swap(moduleOps_);
    }
    for (PendingModuleOp &op : batch) {
        std::string err;
        std::string path;
        bool ok = false;
        if (!sim) {
            err = "simulation not ready";
        } else if (op.isCreate) {
            ok = createNedModule(sim, op.parentPath, op.nedType, op.instanceName, op.params, &path,
                                 &err);
            if (ok && ctx_) {
                ctx_->lastCreatedModulePath = path;
            }
        } else {
            path = op.modulePath;
            ok = deleteNedModule(sim, op.modulePath, &err);
        }
        if (!ok && ctx_ && !err.empty()) {
            ctx_->lastError = err;
        }
        if (ctx_ && ctx_->onModuleOpDone) {
            ctx_->onModuleOpDone(ok, op.isCreate ? std::string("create") : std::string("delete"),
                                 path, err);
        }
    }
}

ClockMode EngineScheduler::mode() const {
    return ctx_ ? ctx_->clockMode : ClockMode::Logical;
}

}  // namespace adapter
}  // namespace simengine
