/**
 * @file main.cpp
 * @brief 【优先级测试】cMessage 在同一仿真时刻按 schedulingPriority 调度。
 *
 * 跑 PriorityProbeScenario：模块投下 6 条消息，main 核对处理顺序。
 * 工作目录建议为 <build>/bin：  test_cmessage_priority.exe
 * VS：Test → test_cmessage_priority → F5。
 */

#include "PriorityProbe.h"
#include "engine/SimulationEngine.h"
#include "simapi/ISimulationControl.h"

#include <iostream>
#include <string>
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

}  // namespace

int main(int argc, char **argv) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;

    const std::string exeDir = executableDir();
    const std::string ned = resolveNedFolder(exeDir);

    std::cout << "======== cMessage 优先级调度测试 ========\n"
              << "  NED 目录 : " << ned << "\n"
              << "  约定     : 数值越小越先；同优先级 FIFO\n\n";

    simengine::SimulationEngine engine;
    if (!(engine.initialize(argc, argv))) {
        std::cerr << "initialize 失败: " << engine.lastError() << "\n";
        return 1;
    }
    if (!(engine.loadModels(ned))) {
        std::cerr << "loadModels 失败: " << engine.lastError() << "\n";
        return 1;
    }
    engine.setClockMode(simengine::ClockMode::Logical);

    models::g_priorityProbe = models::PriorityProbeControl();
    if (!(engine.start("simengine.scenarios.PriorityProbeScenario", 0.0))) {
        std::cerr << "start 失败: " << engine.lastError() << "\n";
        engine.stop(true);
        return 1;
    }
    engine.waitUntilIdle();
    engine.stop(true);

    const std::vector<std::string> expected = {
        "high", "mid", "low", "fifoA", "fifoB", "fifoC"};
    const std::vector<std::string> &got = models::g_priorityProbe.order;

    std::cout << "  期望顺序 : " << joinOrder(expected) << "\n"
              << "  实际顺序 : " << joinOrder(got) << "\n";

    if (!(models::g_priorityProbe.finished)) {
        std::cerr << "finish() 未调用，仿真可能异常结束\n";
        return 1;
    }
    if (got != expected) {
        std::cerr << "优先级顺序不符合约定\n";
        return 1;
    }
    std::cout << "\n通过。同一时刻 High 先于 Normal 先于 Low；同档保持 FIFO。\n";
    return 0;
}
