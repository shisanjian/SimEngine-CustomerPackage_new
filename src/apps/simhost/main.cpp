/**

 * @file main.cpp

 * @brief 插件化宿主（SimHost.exe）— 常驻事件循环

 *

 * 宿主职责：

 * 1) 解析插件目录 / 可选的 plugins.json 路径

 * 2) 订阅 HostQuitEvent；收到后结束主循环并 unloadAll

 * 3) 装载并启动插件（sample.echo 可 startAsync；其它插件也可控引擎）

 * 4) 主线程保持事件循环；仿真结束不退出

 * 5) Ctrl+C / SIGTERM 通过总线发布 HostQuitEvent（与插件退出路径一致）

 *

 * 用法（工作目录建议为 bin/）：

 *   SimHost.exe [nedFolder] [networkName] [timeLimitSec] [pluginsDir] [pluginsJson]
 *   可选：任意位置加 --clock=logical|wall（缺省 logical）
 *   可选：仿真已经启动之后加 --replay=记录文件.srec ，只开回放，不停止这场仿真

 */



#include "simapi/BusEvents.h"

#include "simapi/ISimulationControl.h"

#include "simfw/EventBus.h"

#include "simfw/PluginManager.h"

#include "simdb/Database.h"
#include "simlogger/LogConfigFile.h"
#include "simlogger/SimLogger.h"
#include "simrecord/Recorder.h"



#include <atomic>

#include <chrono>

#include <clocale>

#include <csignal>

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

#include <limits.h>

#endif



namespace {



std::atomic<bool> g_running(true);

simfw::PluginManager *g_pm = nullptr;



/** 将控制台输入输出码页设为 UTF-8。 */

void setupConsoleUtf8(void) {

#if defined(_WIN32)

    SetConsoleOutputCP(CP_UTF8);

    SetConsoleCP(CP_UTF8);

    setlocale(LC_ALL, ".UTF-8");

#endif

}



/** 从完整路径中取出所在目录部分。 */

std::string dirnameOf(const std::string &path) {

    const std::string::size_type pos = path.find_last_of("/\\");

    if (pos == std::string::npos) {

        return ".";

    }

    if (pos == 0) {

        return path.substr(0, 1);

    }

    return path.substr(0, pos);

}



/** 解析当前可执行文件所在目录。 */

std::string executableDir(void) {

#if defined(_WIN32)

    char buf[MAX_PATH] = {0};

    const DWORD n = GetModuleFileNameA(0, buf, MAX_PATH);

    if ((n == 0) || (n >= MAX_PATH)) {

        return ".";

    }

    return dirnameOf(buf);

#else

    char buf[PATH_MAX] = {0};

    const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);

    if (n <= 0) {

        return ".";

    }

    buf[n] = '\0';

    return dirnameOf(buf);

#endif

}



/** 解析插件目录：第 4 个位置参数（跳过 --clock= 等开关）。 */
std::string resolvePluginsDir(int argc, char **argv, const std::string &exeDir) {
    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        if ((!(argv[i])) || (argv[i][0] == '\0')) {
            continue;
        }
        if ((argv[i][0] == '-') && (argv[i][1] == '-')) {
            continue;
        }
        ++positional;
        if (positional == 4) {
            return argv[i];
        }
    }
    return exeDir + "/plugins";
}



/** 请求引擎停止（若已装载）。 */

void requestEngineStop(void) {

    if (!(g_pm)) {

        return;

    }

    simfw::IPlugin *enginePlugin = g_pm->findPlugin("simengine.core");

    if (!(enginePlugin)) {

        return;

    }

    simengine::ISimulationControl *eng = static_cast<simengine::ISimulationControl *>(

        enginePlugin->queryInterface(simengine::kSimulationControlIid));

    if (eng) {

        eng->requestStop();

    }

}



/**

 * Ctrl+C / SIGTERM：向总线发布 HostQuitEvent。

 * 实际退出由订阅回调置 g_running=false（不在此直接改标志，保证路径统一）。

 */

void onHostSignal(int) {

    if (g_pm) {

        g_pm->eventBus().publish(simapi::HostQuitEvent("signal"));

    } else {

        g_running.store(false);

    }

}



}  // namespace



/** @brief 宿主入口：装载插件后常驻；收到 HostQuitEvent 后退出。 */

int main(int argc, char **argv) {

    setupConsoleUtf8();

    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;

    const std::string exeDir = executableDir();

    const std::string productRoot = dirnameOf(exeDir);

    const std::string pluginsDir = resolvePluginsDir(argc, argv, exeDir);

    const std::string defaultConfig = productRoot + "/config/plugins.json";

    const std::string loggerConfigPath = productRoot + "/config/logger.json";
    simlogger::LoggerConfig logConfig;
    std::string logConfigError;
    if (!(simlogger::applyLoggerConfigFile(loggerConfigPath, &logConfig, productRoot, &logConfigError))) {
        // 文件缺失或写错：整份退回缺省，并保持原来宿主里写死的那几项
        logConfig.logDirectory = productRoot + "/config/logs";
        logConfig.fileEnabled = true;
        logConfig.consoleEnabled = true;
        logConfig.indexEnabled = false;
        logConfig.categoryLevels[simlogger::categoryIndex(simlogger::LogCategory::Plugin)] =
            simlogger::LogLevel::Debug;
        std::cerr << "日志配置使用代码缺省值：" << logConfigError << std::endl;
    }
    simlogger::SimLogger::instance().initialize(logConfig);
    const std::string recordConfigPath = productRoot + "/config/record.json";
    if (!(simrecord::Recorder::instance().loadTopicConfig(recordConfigPath))) {
        std::cerr << "记录主题使用默认（不记录）："
                  << simrecord::Recorder::instance().lastError() << std::endl;
    }
    const std::string databaseConfigPath = productRoot + "/config/database.json";
    const bool databaseReady = simdb::Database::instance().initialize(databaseConfigPath);
    std::string databaseUser;
    if (!(databaseReady)) {
        std::cerr << "数据库未连接：" << simdb::Database::instance().lastError() << std::endl;
    } else {
        const simdb::QueryResult who = simdb::Database::instance().query("SELECT USER");
        if ((who.ok()) && (!(who.rows.empty())) && (!(who.rows[0].empty())) && (!(who.rows[0][0].isNull()))) {
            databaseUser = who.rows[0][0].asString();
        } else {
            databaseUser = who.ok() ? "没有用户行" : who.error;
            std::cerr << "数据库已连接但读取当前用户失败：" << databaseUser << std::endl;
        }
    }
    SIM_LOG_SCOPE_C("SimHost", simlogger::LogCategory::System);
    SIM_INFO() << "SimHost 启动（常驻；总线 HostQuitEvent 退出）"
               << " 产物根目录=" << productRoot
               << " 插件目录=" << pluginsDir
               << " 清单文件=" << defaultConfig
               << " 日志配置=" << loggerConfigPath
               << " 记录配置=" << recordConfigPath
               << " 数据库配置=" << databaseConfigPath
               << " 数据库=" << (databaseReady ? "已连接" : "未连接")
               << " 数据库用户=" << databaseUser
               << " 退出方式=publish HostQuitEvent / Ctrl+C";



    simfw::PluginManager pm;

    g_pm = &pm;

    pm.setHostDirectory(productRoot);

    pm.setHostArguments(argc, argv);



    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        if ((!(argv[i])) || (argv[i][0] == '\0')) {
            continue;
        }
        if ((argv[i][0] == '-') && (argv[i][1] == '-')) {
            continue;
        }
        ++positional;
        if (positional == 5) {
            pm.setPluginConfigPath(argv[i]);
            SIM_INFO() << "指定插件配置 " << argv[i];
            break;
        }
    }



    // 先订阅退出消息，再装载插件（避免漏收）

    simfw::EventBus::Handle subLoad = pm.eventBus().subscribe<simapi::PluginLoadRequest>(
        [&pm](const simapi::PluginLoadRequest &ev) { pm.enqueueLoad(ev.requestId, ev.path); });
    simfw::EventBus::Handle subUnload = pm.eventBus().subscribe<simapi::PluginUnloadRequest>(
        [&pm](const simapi::PluginUnloadRequest &ev) {
            pm.enqueueUnload(ev.requestId, ev.pluginId);
        });

    simfw::EventBus::Handle subQuit = pm.eventBus().subscribe<simapi::HostQuitEvent>(

        [](const simapi::HostQuitEvent &ev) {

            requestEngineStop();

            g_running.store(false);

            SIM_INFO() << "SimHost 收到 HostQuitEvent"

                       << (ev.reason.empty() ? "" : (" reason=" + ev.reason))

                       << "，退出事件循环";

        });



    simfw::Result r = pm.loadDirectory(pluginsDir);

    if (!(r.ok())) {

        SIM_ERROR() << "加载插件失败: " << r.message;

        pm.eventBus().unsubscribe(simapi::HostQuitEvent::topic(), subQuit);
        pm.eventBus().unsubscribe(simapi::PluginLoadRequest::topic(), subLoad);
        pm.eventBus().unsubscribe(simapi::PluginUnloadRequest::topic(), subUnload);

        g_pm = nullptr;

        simdb::Database::instance().shutdown();
        simlogger::SimLogger::instance().shutdown();

        return 1;

    }



    SIM_INFO() << "已装载插件（顺序即启动顺序）:";

    const std::vector<std::string> ids = pm.listPluginIds();

    for (std::size_t i = 0; i < ids.size(); ++i) {

        SIM_INFO() << "  " << (i + 1) << ". " << ids[i] << " ["

                   << simfw::pluginStateToString(pm.pluginState(ids[i])) << "]";

    }



    std::signal(SIGINT, onHostSignal);

#ifdef SIGTERM

    std::signal(SIGTERM, onHostSignal);

#endif



    std::string replayFile;
    for (int i = 1; i < argc; ++i) {
        const std::string prefix = "--replay=";
        if ((argv[i]) && (std::string(argv[i]).compare(0, prefix.size(), prefix) == 0)) {
            replayFile = std::string(argv[i]).substr(prefix.size());
        }
    }
    if (!(replayFile.empty())) {
        simfw::IPlugin *enginePlugin = pm.findPlugin("simengine.core");
        simengine::ISimulationControl *eng = enginePlugin
            ? static_cast<simengine::ISimulationControl *>(
                  enginePlugin->queryInterface(simengine::kSimulationControlIid))
            : 0;
        if (!(eng)) {
            SIM_ERROR() << "指定了 --replay 但没有仿真控制接口";
        } else {
            simengine::ReplayChoice choice;
            choice.enabled = true;
            choice.recordFile = replayFile;
            choice.scale = 0.0;
            choice.fromSimTimeSec = -1.0;
            if (!(eng->applyReplay(choice))) {
                SIM_ERROR() << "仿真过程中开启回放失败: " << eng->lastError();
            } else {
                SIM_INFO() << "仿真过程中已开启回放 " << replayFile;
            }
        }
    }

    SIM_INFO() << "进入常驻事件循环（publish simapi::HostQuitEvent 或 Ctrl+C 退出）";

    while (g_running.load()) {

        pm.drainHotplug();

        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    }



    SIM_INFO() << "正在卸载插件";

    pm.eventBus().unsubscribe(simapi::HostQuitEvent::topic(), subQuit);
    pm.eventBus().unsubscribe(simapi::PluginLoadRequest::topic(), subLoad);
    pm.eventBus().unsubscribe(simapi::PluginUnloadRequest::topic(), subUnload);

    pm.drainHotplug();
    pm.unloadAll();

    g_pm = nullptr;

    SIM_INFO() << "SimHost 退出。";

    simdb::Database::instance().shutdown();
    simlogger::SimLogger::instance().shutdown();

    return 0;

}


