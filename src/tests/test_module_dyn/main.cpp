/**
 * @file main.cpp
 * @brief 【示例 / 测试】运行中查询、动态创建、删除 NED simple 模块。
 *
 * ---------------------------------------------------------------------------
 * 演示的是什么
 * ---------------------------------------------------------------------------
 * 插件或测试程序拿到 SimulationEngine / ISimulationControl 后，不必改 NED 静态树，
 * 也能在运行中的仿真上（不必 pause）：
 *   createModule / deleteModule 立刻入队，下一帧 takeNextEvent 前 flush
 *   listModules / moduleExists / getModuleInfo  — 查树；要稳定快照仍可先 pause
 *
 * 本文件走的是「直接调引擎 API」。插件若只有 EventBus、没有接口指针，请看
 * EchoPlugin::startDynModuleDemo()：CreateModuleEvent / DeleteModuleEvent，
 * 回执是 flush 之后的 ModuleOpResultEvent（调用方不必自建线程）。
 *
 * ---------------------------------------------------------------------------
 * 场景怎么搭
 * ---------------------------------------------------------------------------
 * DummyDynScenario 静态只有 PauseHost（远期 keepAlive，保持 Running）。
 * DummySimple 的 NED 已加载，但不在场景 submodules 里——由本 main 异步 create。
 *
 * DummySimple 的 Define_Module 在本 exe。SimHost 要用动态模块请 create
 * simengine.samples.DynDemoSimple（编在 libsimengine.dll 里）。
 *
 * ---------------------------------------------------------------------------
 * 三步检查
 * ---------------------------------------------------------------------------
 * [1] Running 后 listModules 能看到 host；create DummySimple "added"（异步），等到 initialize
 * [2] 拒绝删除网络根；delete "added" 后等到 moduleExists 为假
 * [3] 短类型名 "DummySimple" 再 create 一次（引擎会补 simengine.tests. 前缀）
 *
 * ---------------------------------------------------------------------------
 * 怎么跑
 * ---------------------------------------------------------------------------
 * 工作目录建议 <build>/bin：
 *   test_module_dyn.exe
 * VS：解决方案文件夹 Test → test_module_dyn → F5（工作目录已是 bin/）。
 */

#include "PauseHost.h"                  // g_dummyDyn：create 次数、tag、路径
#include "engine/SimulationEngine.h"    // 本测试直接持有引擎（插件则 queryInterface）
#include "simapi/ISimulationControl.h"  // ModuleInfo / ClockMode

#include <chrono>    // waitUntil 超时
#include <functional>
#include <iostream>  // 打印步骤
#include <map>       // createModule 的 NED 参数表
#include <string>
#include <thread>    // 等待 flush 时 sleep
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>  // 控制台 UTF-8、exe 路径、文件是否存在
#else
#include <unistd.h>
#endif

namespace {  // 本文件内部辅助，不导出

/** @brief Windows 下把控制台设为 UTF-8，避免中文乱码。 */
void setupConsoleUtf8(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

/**
 * @brief 去掉路径最后一级。
 * @note 行注释末尾不要写反斜杠，否则会把下一行拼进注释。
 */
std::string dirnameOf(const std::string &path) {
    const std::string::size_type pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return ".";
    }
    return path.substr(0, pos);
}

/** @brief 本 exe 所在目录（通常是产物 bin/）。 */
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

/**
 * @brief loadModels 用的 NED 根（config/ned）。
 *
 * 产物布局：bin/ 与 config/ 同级。POST_BUILD 会把源码 config/ned、config/scenarios 拷过去。
 */
std::string resolveNedFolder(const std::string &exeDir) {
    const std::string productRoot = dirnameOf(exeDir);
    const std::string staged = productRoot + "/config/ned";
    if (pathExists(staged)) {
        return staged;
    }
    return exeDir + "/../config/ned";
}

/**
 * @brief 等到 pred 为真或超时。用于等异步 create/delete 在仿真线程 flush。
 */
bool waitUntil(const std::function<bool()> &pred, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while (!(pred())) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

}  // namespace

int main(int argc, char **argv) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;  // 日志立刻刷出，失败时也能看到进行到哪一步

    const std::string ned = resolveNedFolder(executableDir());
    std::cout << "======== 动态模块增删示例 ========\n"
              << "  NED : " << ned << "\n\n";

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

    if (!(engine.startAsync("simengine.scenarios.DummyDynScenario", 0.0))) {
        std::cerr << "startAsync 失败: " << engine.lastError() << "\n";
        engine.stop(true);
        return 1;
    }
    if (!(waitUntil([&engine] { return engine.isBusy() && engine.isRunning(); }, 10.0))) {
        std::cerr << "等待 Running 超时\n";
        engine.stop(true);
        return 1;
    }

    // ---------- [1] 查询 + create ----------
    // parentPath 空字符串 = 网络根 DummyDynScenario
    const std::vector<simengine::ModuleInfo> before = engine.listModules("", true);
    bool sawHost = false;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].name == "host") {
            sawHost = true;
        }
    }

    std::map<std::string, std::string> params;
    params["tag"] = "hello";  // 对应 DummySimple 的 string tag；STRING 类型按赋值写入
    const bool queued =
        engine.createModule("", "simengine.tests.DummySimple", "added", params);
    if (!(queued)) {
        std::cerr << "createModule 入队失败: " << engine.lastError() << "\n";
        engine.stop(true);
        return 1;
    }
    if (!(waitUntil([] { return models::g_dummyDyn.created >= 1; }, 5.0))) {
        std::cerr << "等待 DummySimple initialize 超时\n";
        engine.stop(true);
        return 1;
    }
    const std::string createdPath = engine.lastCreatedModulePath();  // 如 DummyDynScenario.added
    simengine::ModuleInfo info;
    const bool gotInfo = engine.getModuleInfo(createdPath, &info);
    const bool existsAfterCreate = engine.moduleExists(createdPath);

    std::cout << "[1] create DummySimple（异步入队，下一帧 flush）\n"
              << "    列模块       : " << before.size() << " (host=" << (sawHost ? "是" : "否")
              << ")\n"
              << "    入队返回     : " << (queued ? "true" : "false") << "\n"
              << "    新路径       : " << createdPath << "\n"
              << "    tag          : " << models::g_dummyDyn.lastTag << "\n"
              << "    created 计数 : " << models::g_dummyDyn.created << "\n";

    bool okCreate = queued && sawHost && existsAfterCreate && gotInfo && info.isSimple &&
                    (info.name == "added") && (models::g_dummyDyn.created == 1) && 
                    models::g_dummyDyn.lastTag == "hello";

    // ---------- [2] 删除：根必须失败，动态节点必须成功 ----------
    const std::string rootPath = engine.networkName().empty() ? std::string("DummyDynScenario")
                                                              : engine.networkName();
    std::string netPath = rootPath;
    const std::string::size_type dot = rootPath.rfind('.');
    if (dot != std::string::npos) {
        netPath = rootPath.substr(dot + 1);  // simengine.scenarios.DummyDynScenario → 实例名
    }
    engine.deleteModule(netPath);  // 入队后 flush 会失败，网络根应仍在
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const bool rootStillThere = engine.moduleExists(netPath);
    engine.deleteModule(createdPath);
    const bool gone = waitUntil([&engine, createdPath] { return !(engine.moduleExists(createdPath)); },
                                5.0);

    std::cout << (okCreate ? "    通过\n" : "    失败\n");
    std::cout << "[2] deleteModule（异步）\n"
              << "    删根后根仍在 : " << (rootStillThere ? "是" : "否") << "\n"
              << "    added 已消失 : " << (gone ? "是" : "否") << "\n";

    bool okDelete = rootStillThere && gone;

    const bool queued2 =
        engine.createModule("", "DummySimple", "again", std::map<std::string, std::string>());
    const bool sawAgain = waitUntil([] { return models::g_dummyDyn.created >= 2; }, 5.0);
    const bool existsAgain = engine.moduleExists(engine.lastCreatedModulePath());
    std::cout << (okDelete ? "    通过\n" : "    失败\n");
    std::cout << "[3] 再 create 短类型名 DummySimple\n"
              << "    入队返回     : " << (queued2 ? "true" : "false") << "\n"
              << "    路径         : " << engine.lastCreatedModulePath() << "\n";
    bool okAgain = (queued2) && (sawAgain) && (existsAgain) && (models::g_dummyDyn.created == 2);
    std::cout << (okAgain ? "    通过\n" : "    失败\n");

    engine.requestStop();  // 内部会先 resume，避免卡在暂停 sleep
    engine.waitUntilIdle();
    engine.stop(true);

    if ((!(okCreate)) || (!(okDelete)) || (!(okAgain))) {
        std::cerr << "\n未通过。插件侧示例见 EchoPlugin::startDynModuleDemo()。\n";
        return 1;
    }
    std::cout << "\n通过。插件侧示例：EchoPlugin::startDynModuleDemo()（SimHost 启动后会打日志）。\n";
    return 0;
}
