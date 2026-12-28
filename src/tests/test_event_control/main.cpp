/**
 * @file main.cpp
 * @brief 【03-03 / 03-04】FES 查询取消 + 事件处理器异常隔离。
 *
 * [1] FaultProbeScenario：boom 抛异常后 keepA/keepB 仍执行
 * [2] EventQueryScenario：pauseNow 暂停后查数量/下一时刻/范围，取消 dropMe，再恢复
 */

#include "FaultProbe.h"
#include "QueryProbe.h"
#include "engine/SimulationEngine.h"
#include "simapi/ISimulationControl.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

void setupConsoleUtf8(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

std::string dirnameOf(const std::string &path) {
    const std::string::size_type pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return ".";
    }
    return path.substr(0, pos);
}

std::string executableDir(void) {
#if defined(_WIN32)
    char buf[MAX_PATH] = {0};
    const DWORD n = GetModuleFileNameA(0, buf, MAX_PATH);
    if ((n == 0) || (n >= MAX_PATH)) {
        return ".";
    }
    return dirnameOf(buf);
#else
    char buf[4096] = {0};
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) {
        return ".";
    }
    buf[n] = '\0';
    return dirnameOf(buf);
#endif
}

bool pathExists(const std::string &p) {
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
#else
    return ::access(p.c_str(), F_OK) == 0;
#endif
}

std::string resolveNedFolder(const std::string &exeDir) {
    const std::string productRoot = dirnameOf(exeDir);
    const std::string staged = productRoot + "/config/ned";
    if (pathExists(staged)) {
        return staged;
    }
    return exeDir + "/../config/ned";
}

std::string joinOrder(const std::vector<std::string> &v) {
    std::string s;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i != 0) {
            s += " -> ";
        }
        s += v[i];
    }
    return s;
}

bool waitPaused(simengine::SimulationEngine &engine, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while (!(engine.isPaused())) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

bool initEngine(simengine::SimulationEngine &engine, const std::string &ned, int argc, char **argv) {
    if (!(engine.initialize(argc, argv))) {
        std::cerr << "initialize 失败: " << engine.lastError() << "\n";
        return false;
    }
    if (!(engine.loadModels(ned))) {
        std::cerr << "loadModels 失败: " << engine.lastError() << "\n";
        return false;
    }
    engine.setClockMode(simengine::ClockMode::Logical);
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;

    const std::string ned = resolveNedFolder(executableDir());
    std::cout << "======== 事件控制 / 异常隔离 ========\n"
              << "  NED : " << ned << "\n\n";

    simengine::SimulationEngine engine;
    if (!(initEngine(engine, ned, argc, argv))) {
        return 1;
    }

    // ---------- [1] 03-04 隔离 ----------
    models::g_faultProbe = models::FaultProbeControl();
    if (!(engine.start("simengine.scenarios.FaultProbeScenario", 0.0))) {
        std::cerr << "FaultProbe start 失败: " << engine.lastError() << "\n";
        engine.stop(true);
        return 1;
    }
    engine.waitUntilIdle();

    const std::vector<std::string> expectIso = {"keepA", "keepB"};
    std::cout << "[1] 异常隔离\n"
              << "    处理顺序 : " << joinOrder(models::g_faultProbe.order) << "\n"
              << "    隔离次数 : " << engine.isolatedHandlerFaults() << "\n";
    bool okIso = (models::g_faultProbe.finished) && (models::g_faultProbe.order == expectIso) && 
                 (engine.isolatedHandlerFaults() >= 1) && (engine.state() != simengine::EngineState::Error);
    std::cout << (okIso ? "    通过\n" : "    失败\n");

    // ---------- [2] 03-03 查询 / 取消（同一引擎，不再 initialize）----------
    models::g_queryProbe = models::QueryProbeControl();
    if (!(engine.startAsync("simengine.scenarios.EventQueryScenario", 0.0))) {
        std::cerr << "EventQuery startAsync 失败: " << engine.lastError() << "\n";
        engine.stop(true);
        return 1;
    }
    if (!(waitPaused(engine, 10.0))) {
        std::cerr << "等待暂停超时\n";
        engine.stop(true);
        return 1;
    }

    const int nBefore = engine.pendingEventCount();
    double nextT = -1.0;
    const bool peeked = engine.peekNextEventTime(&nextT);
    const std::vector<simengine::PendingEventInfo> range =
        engine.queryEvents(0.0, 1.0);
    const int nCancel =
        engine.cancelEvents(models::g_queryProbe.modulePath, "dropMe");
    const int nAfter = engine.pendingEventCount();

    std::cout << "[2] FES 查询/取消\n"
              << "    模块路径 : " << models::g_queryProbe.modulePath << "\n"
              << "    暂停时数量 : " << nBefore << "\n"
              << "    下一时刻   : " << (peeked ? std::to_string(nextT) : std::string("(空)")) << "\n"
              << "    范围条数   : " << range.size() << "\n"
              << "    取消 dropMe: " << nCancel << " 余 " << nAfter << "\n";

    bool okQuery = (nBefore >= 3) && (peeked) && (nCancel == 1) && (nAfter == nBefore - 1);
    bool sawDrop = false;
    bool sawKeepA = false;
    bool sawKeepB = false;
    for (std::size_t i = 0; i < range.size(); ++i) {
        if (range[i].name == "dropMe") {
            sawDrop = true;
        }
        if (range[i].name == "keepA") {
            sawKeepA = true;
        }
        if (range[i].name == "keepB") {
            sawKeepB = true;
        }
    }
    okQuery = okQuery && sawDrop && sawKeepA && sawKeepB;

    engine.resume();
    engine.waitUntilIdle();
    const std::vector<std::string> expectQ = {"keepA", "keepB"};
    std::cout << "    恢复后顺序 : " << joinOrder(models::g_queryProbe.order) << "\n";
    okQuery = (okQuery) && (models::g_queryProbe.finished) && (models::g_queryProbe.order == expectQ);
    std::cout << (okQuery ? "    通过\n" : "    失败\n");

    engine.stop(true);
    if ((!(okIso)) || (!(okQuery))) {
        std::cerr << "\n未通过。\n";
        return 1;
    }
    std::cout << "\n通过。\n";
    return 0;
}
