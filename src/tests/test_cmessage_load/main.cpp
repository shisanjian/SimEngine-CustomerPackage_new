/**
 * @file main.cpp
 * @brief 【负载测试】cMessage 在仿真过程中的强度：固定次数耗时 + 1 秒墙钟吞吐。
 *
 * ---------------------------------------------------------------------------
 * 测的是什么
 * ---------------------------------------------------------------------------
 * 通过 SimulationEngine 嵌入 OMNeT++，跑 LoadPumpScenario。模块用一条 cMessage
 * 反复 scheduleAt，走完整离散事件路径（FES 插入/取出/executeEvent/handleMessage）。
 * 时钟必须是 Logical：Wall 模式会对齐墙钟，测不到内核极限。
 *
 * ---------------------------------------------------------------------------
 * 两场测试（同一进程、同一引擎实例，中间不能 stop(true) 关内核）
 * ---------------------------------------------------------------------------
 * [1] 固定次数：缺省 100000（十万），可用 argv[1] 覆盖
 * [2] 1 秒墙钟：initialize 起满约 1 秒，看 handleMessage 次数
 *
 * 为何两场共用一个 SimulationEngine：stop(true) 会拆掉 OMNeT++ 类型注册表，
 * 第二场再 initialize 可能报 Class "omnetpp::cModule" not found。
 *
 * ---------------------------------------------------------------------------
 * 怎么跑
 * ---------------------------------------------------------------------------
 * 工作目录建议为 <build>/bin（与 SimHost 相同，好找 config/ 与 DLL）：
 *   test_cmessage_load.exe
 *   test_cmessage_load.exe 1000000
 *
 * VS：解决方案文件夹 Test → 设为启动项目 → F5。工作目录已写成 bin/。
 * 依赖 SimHost 的 POST_BUILD 把 config/ned、config/scenarios 拷到产物根 config/。
 */

#include "LoadPump.h"                   // g_loadPump：开跑前写目标，结束后读 handled
#include "engine/SimulationEngine.h"    // 嵌入式引擎：initialize / loadModels / start
#include "simapi/ISimulationControl.h"  // ClockMode::Logical

#include <chrono>    // 墙钟计时（整场 start～waitUntilIdle）
#include <cstdint>   // std::uint64_t
#include <cstdlib>   // std::strtoull 解析命令行次数
#include <iostream>  // 打印结果
#include <string>    // NED 路径

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN  // 减少 windows.h 拉入的套接字等头
#endif
#include <windows.h>  // GetModuleFileNameA / 控制台代码页 / GetFileAttributesA
#else
#include <unistd.h>
#endif

namespace {  // 本文件内部辅助函数，不导出

/** @brief Windows 下把控制台输入输出设为 UTF-8，避免中文结果乱码。 */
void setupConsoleUtf8(void) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);  // 标准输出
    SetConsoleCP(CP_UTF8);        // 标准输入
#endif
}

/**
 * @brief 去掉路径最后一级，得到所在目录。
 * @param path 文件或目录路径
 * @return 父目录；没有分隔符时返回 "."
 */
std::string dirnameOf(const std::string &path) {
    // 同时认 '/' 与 '\'：Windows 常见两种写法。注意：行注释末尾不能写反斜杠，
    // 否则预处理器会把下一行拼进来（行拼接发生在去注释之前）。
    const std::string::size_type pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return ".";  // 相对当前目录
    }
    return path.substr(0, pos);
}

/**
 * @brief 本 exe 所在目录（即通常的 bin/）。
 * @return 绝对或规范化目录；失败返回 "."
 */
std::string executableDir(void) {
#if defined(_WIN32)
    char buf[MAX_PATH] = {0};
    const DWORD n = GetModuleFileNameA(0, buf, MAX_PATH);  // 0 = 本进程 exe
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

/**
 * @brief 路径是否存在（文件或目录均可）。
 * @param p UTF-8/ANSI 路径，与当前代码页一致即可
 */
bool pathExists(const std::string &p) {
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
#else
    return ::access(p.c_str(), F_OK) == 0;
#endif
}

/**
 * @brief 解析 NED 根目录（loadModels 的参数，对应 config/ned）。
 *
 * 布局约定：bin/ 与 config/ 同级（产物根）。SimHost POST_BUILD 会把源码树
 * config/ned 拷到 <产物根>/config/ned。找不到再退回 exe 的上一级 config/ned。
 */
std::string resolveNedFolder(const std::string &exeDir) {
    const std::string productRoot = dirnameOf(exeDir);  // bin 的上一级
    const std::string staged = productRoot + "/config/ned";
    if (pathExists(staged)) {
        return staged;
    }
    return exeDir + "/../config/ned";  // 尚未拷贝时的兜底（相对路径）
}

/**
 * @brief 按统一格式打印一场测试：次数、毫秒、每秒次数。
 * @param title 小节标题
 * @param count 实际完成的 handleMessage 次数
 * @param sec   墙钟秒（含搭网/收尾，略大于纯事件循环）
 */
void printResult(const char *title, std::uint64_t count, double sec) {
    const double ms = sec * 1000.0;
    const double rate = (sec > 0.0) ? (static_cast<double>(count) / sec) : 0.0;
    std::cout << title << "\n"
              << "    完成次数 : " << count << "\n"
              << "    墙钟耗时 : " << ms << " ms\n"
              << "    吞吐     : " << rate << " 次/秒\n";
}

/**
 * @brief 跑一场 LoadPumpScenario。
 * @param engine 复用的引擎；第一场才 initialize/loadModels
 * @param first  true=本进程第一场，需要初始化内核并加载 NED
 * @param ned    config/ned 路径
 * @param argc,argv 转给 OMNeT 环境。argv[1] 同时被本程序当作次数覆盖；
 *                  initialize 仍传入完整参数，内核一般忽略非 -f/-u 的多余项。
 * @return 成功 true；失败已向 stderr 打 lastError
 *
 * start 的时间上限传 0：不按仿真秒截断，由模块 endSimulation() 结束。
 * waitUntilIdle 与 start 内部 join 重复一次无害，保证工作线程已退出再读 g_loadPump。
 */
bool runOnce(simengine::SimulationEngine &engine, bool first, const std::string &ned, int argc, char **argv) {
    if (first) {
        if (!(engine.initialize(argc, argv))) {
            std::cerr << "initialize 失败: " << engine.lastError() << "\n";
            return false;
        }
        if (!(engine.loadModels(ned))) {
            std::cerr << "loadModels 失败: " << engine.lastError() << "\n";
            return false;
        }
        engine.setClockMode(simengine::ClockMode::Logical);  // 尽快推进，不对齐墙钟
    }
    if (!(engine.start("simengine.scenarios.LoadPumpScenario", 0.0))) {
        std::cerr << "start 失败: " << engine.lastError() << "\n";
        return false;
    }
    engine.waitUntilIdle();  // 工作线程已 join，finish() 已写回 handled
    return true;
}

}  // namespace

/**
 * @brief 测试入口：解析次数 → 第一场固定次数 → 第二场 1 秒 → 关闭内核。
 */
int main(int argc, char **argv) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;  // 日志立刻刷出，避免崩溃时缓冲区丢失

    std::uint64_t count = 100000;  // 缺省十万次
    if ((argc >= 2) && (argv[1]) && (argv[1][0] != '\0')) {
        count = static_cast<std::uint64_t>(std::strtoull(argv[1], 0, 10));
        if (count == 0) {
            count = 100000;  // 非法/0 时回退缺省，避免一场都不跑
        }
    }

    const std::string exeDir = executableDir();
    const std::string ned = resolveNedFolder(exeDir);

    std::cout << "======== cMessage 仿真负载测试 ========\n"
              << "  可执行目录 : " << exeDir << "\n"
              << "  NED 目录   : " << ned << "\n"
              << "  网络       : simengine.scenarios.LoadPumpScenario\n"
              << "  时钟       : Logical（尽快推进）\n\n";

    simengine::SimulationEngine engine;  // 两场共用；析构前显式 stop(true)

    // 切勿在两场之间 stop(true)：会拆掉 OMNeT++ 类型注册表，第二场 initialize
    // 可能报 Class "omnetpp::cModule" not found。第一场 first=true 才 loadModels。

    // ---------- [1] 固定次数 ----------
    models::g_loadPump = models::LoadPumpControl();  // 清零 handled，恢复缺省标志
    models::g_loadPump.targetCount = count;
    models::g_loadPump.oneSecondMode = false;
    const auto t0 = std::chrono::steady_clock::now();
    if (!(runOnce(engine, true, ned, argc, argv))) {
        return 1;
    }
    const double sec0 = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printResult("[1] 固定次数（cMessage 自调度）", models::g_loadPump.handled, sec0);

    // ---------- [2] 1 秒墙钟尽量跑（不再 initialize）----------
    models::g_loadPump = models::LoadPumpControl();
    models::g_loadPump.targetCount = 0;     // 1 秒模式不看次数
    models::g_loadPump.oneSecondMode = true;
    const auto t1 = std::chrono::steady_clock::now();
    if (!(runOnce(engine, false, ned, argc, argv))) {
        return 1;
    }
    const double sec1 = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    printResult("[2] 1 秒墙钟尽量跑", models::g_loadPump.handled, sec1);

    engine.stop(true);  // 全部测完再关内核

    std::cout << "\n测试结束。可用参数覆盖固定次数，例如: test_cmessage_load.exe 1000000\n";
    return 0;
}
