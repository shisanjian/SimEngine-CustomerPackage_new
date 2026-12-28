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
#include "simlogger/SimLogger.h"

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

#include <iostream>

using namespace omnetpp;

namespace simengine {
namespace adapter {

int64_t TunableRealTimeScheduler::monotonicUsecs(void) {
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

void TunableRealTimeScheduler::startRun(void) {
    cRealTimeScheduler::startRun();
    baseTime = monotonicUsecs();
}

void TunableRealTimeScheduler::executionResumed(void) {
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

cEvent *TunableRealTimeScheduler::takeNextEvent(void) {
    cEvent *event = sim->getFES()->peekFirst();
    if (!(event)) {
        throw cTerminationException(E_ENDEDOK);
    }

    const simtime_t eventSimtime = event->getArrivalTime();
    const int64_t targetTime = baseTime + toUsecs(eventSimtime);
    const int64_t currentTime = monotonicUsecs();
    if (targetTime > currentTime) {
        if (!(waitUntilSafe(targetTime))) {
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

std::string EngineScheduler::str(void) const {
    switch (mode()) {
    case ClockMode::Logical:
        return "logical discrete-event scheduling";
    case ClockMode::Wall:
        return realtime_.str();
    default:
        break;
    }
    return "engine scheduler";
}

void EngineScheduler::startRun(void) {
    sequential_.startRun();
    if (mode() == ClockMode::Wall) {
        realtime_.beginRun();
        if ((ctx_) && (ctx_->realtimeScale > 0.0)) {
            realtime_.applyOmnetScaling(ctx_->realtimeScale);
        }
    }
}

void EngineScheduler::endRun(void) {
    sequential_.endRun();
    realtime_.endRun();
}

void EngineScheduler::executionResumed(void) {
    if (mode() == ClockMode::Wall) {
        realtime_.executionResumed();
    }
}

cEvent *EngineScheduler::guessNextEvent(void) {
    return active()->guessNextEvent();
}

cEvent *EngineScheduler::takeNextEvent(void) {
    while (1) {
        flushPending();
        if ((isEngineStopRequested()) || (isEnginePauseRequested())) {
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

void EngineScheduler::flushPending(void) {
    flushing_.store(true);                                  // 队列已取走、模块还在创建时，外面仍应视为没完成
    flushInjects();
    flushModuleOps();
    clearEngineFlushRequest();
    flushing_.store(false);
}

bool EngineScheduler::moduleOpsIdle(void) {
    if (flushing_.load()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(injectMu_);
    return moduleOps_.empty();
}

void EngineScheduler::putBackEvent(cEvent *event) {
    active()->putBackEvent(event);
}

void EngineScheduler::onClockChanged(void) {
    if ((mode() == ClockMode::Wall) && (ctx_) && (ctx_->realtimeScale > 0.0)) {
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

bool EngineScheduler::hasPending(void) {
    std::lock_guard<std::mutex> lock(injectMu_);
    return (!(injects_.empty())) || (!(moduleOps_.empty()));
}

cScheduler *EngineScheduler::active(void) {
    if (mode() == ClockMode::Wall) {
        return &realtime_;
    }
    return &sequential_;
}

namespace {

const int kMaxReportedDropPaths = 8;
const size_t kMaxTailCandidates = 3;

void collectTailMatches(cModule *root, const std::string &tail, std::vector<std::string> *out,
                        size_t limit) {
    if ((root == nullptr) || (out->size() >= limit)) {
        return;
    }
    const std::string full = root->getFullPath();
    const size_t dot = full.rfind('.');
    const std::string last = (dot == std::string::npos) ? full : full.substr(dot + 1);
    if (last == tail) {
        out->push_back(full);
    }
    for (cModule::SubmoduleIterator it(root); (!(it.end())) && (out->size() < limit); ++it) {
        collectTailMatches(*it, tail, out, limit);
    }
}

std::string topLevelNames(cModule *systemModule) {
    std::string names;
    if (systemModule == nullptr) {
        return names;
    }
    int n = 0;
    for (cModule::SubmoduleIterator it(systemModule); !(it.end()); ++it) {
        if (n != 0) {
            names += ", ";
        }
        names += (*it)->getFullName();
        ++n;
        if (n >= 8) {
            names += ", ...";
            break;
        }
    }
    return names;
}

}  // namespace

void EngineScheduler::noteDroppedInject(const PendingInject &inj) {
    ++droppedInjects_;
    if (droppedPaths_.find(inj.modulePath) != droppedPaths_.end()) {
        return;
    }
    if (static_cast<int>(droppedPaths_.size()) >= kMaxReportedDropPaths) {
        ++droppedPathsOverflow_;
        return;
    }
    droppedPaths_.insert(inj.modulePath);

    cModule *sys = sim ? sim->getSystemModule() : nullptr;
    const size_t dot = inj.modulePath.rfind('.');
    const std::string tail =
        (dot == std::string::npos) ? inj.modulePath : inj.modulePath.substr(dot + 1);
    std::vector<std::string> candidates;
    collectTailMatches(sys, tail, &candidates, kMaxTailCandidates);

    const std::size_t fieldCount = inj.binary ? inj.bytes.size() : inj.fields.size();
    if (simlogger::SimLogger::instance().isInitialized()) {
        SIM_WARN(simlogger::LogCategory::Plugin)
            << "[注入] 目标模块不存在：" << inj.modulePath << "，本条已丢弃（载荷 "
            << fieldCount << "）。injectData 入队时已经返回，这里是落地失败";
    } else {
        std::cout << "[注入] 目标模块不存在：" << inj.modulePath << "，本条已丢弃（载荷 "
                  << fieldCount << "）" << std::endl;
    }
    std::string hint = topLevelNames(sys);
    if (!(hint.empty())) {
        hint = "可用顶层模块：" + hint;
    }
    if (!(candidates.empty())) {
        if (!(hint.empty())) {
            hint += "；";
        }
        hint += "尾段同名的候选：";
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (i != 0) {
                hint += ", ";
            }
            hint += candidates[i];
        }
    }
    if (!(hint.empty())) {
        if (simlogger::SimLogger::instance().isInitialized()) {
            SIM_WARN(simlogger::LogCategory::Plugin) << "[注入] " << hint;
        } else {
            std::cout << "[注入] " << hint << std::endl;
        }
    }
}

void EngineScheduler::flushInjects(void) {
    std::vector<PendingInject> batch;
    {
        std::lock_guard<std::mutex> lock(injectMu_);
        batch.swap(injects_);
    }
    if (!(sim)) {
        for (const PendingInject &inj : batch) {
            noteDroppedInject(inj);
        }
        return;
    }
    for (const PendingInject &inj : batch) {
        cModule *mod = sim->findModuleByPath(inj.modulePath.c_str());
        cSimpleModule *simple = dynamic_cast<cSimpleModule *>(mod);
        if ((!(simple)) && (mod)) {
            simple = dynamic_cast<cSimpleModule *>(mod->getSubmodule("core"));
        }
        if (!(simple)) {
            noteDroppedInject(inj);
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

void EngineScheduler::flushModuleOps(void) {
    std::vector<PendingModuleOp> batch;
    {
        std::lock_guard<std::mutex> lock(injectMu_);
        batch.swap(moduleOps_);
    }
    for (PendingModuleOp &op : batch) {
        std::string err;
        std::string path;
        simapi::ModuleOpError errKind = simapi::ModuleOpError::None;
        bool ok = false;
        if (!(sim)) {
            err = "simulation not ready";
            errKind = simapi::ModuleOpError::SimulationNotReady;
        } else if (op.isCreate) {
            ok = createNedModule(sim, op.parentPath, op.nedType, op.instanceName, op.params, &path,
                                 &err, &errKind);
            if ((ok) && (ctx_)) {
                ctx_->lastCreatedModulePath = path;
            }
        } else {
            path = op.modulePath;
            ok = deleteNedModule(sim, op.modulePath, &err, &errKind);
        }
        if ((!(ok)) && (ctx_) && (!(err.empty()))) {
            ctx_->lastError = err;
        }
        if ((ctx_) && (ctx_->onModuleOpDone)) {
            ctx_->onModuleOpDone(ok, op.isCreate ? simapi::ModuleOp::Create : simapi::ModuleOp::Delete,
                                 path, errKind, err);
        }
    }
}

ClockMode EngineScheduler::mode(void) const {
    return ctx_ ? ctx_->clockMode : ClockMode::Logical;
}

}  // namespace adapter
}  // namespace simengine
