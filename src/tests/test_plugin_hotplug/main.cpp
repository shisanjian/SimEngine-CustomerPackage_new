/**
 * @file main.cpp
 * @brief 运行期装卸插件的回归测试。
 *
 * 覆盖的因素（和 doc/插件热插拔.md 对应）：
 *   文件    打不开、文件头不是动态库、没有三个导出、ABI 不一致、onInit 失败后库已释放
 *   依赖    缺必需依赖、重复 id、用文件名卸载、可选依赖不挡卸载、必需依赖返回 Busy
 *   总线    只入队不执行；drain 后才装；结果事件带回请求号、动作和状态码
 *   插件发请求  插件没有 loadPlugin，只能发布 PluginLoadRequest，由宿主订阅再入队。
 *                待装路径放在宿主目录的 next_load.txt，不走环境变量
 *   订阅归属  onInit 里订的随插件摘掉；自己 new 的线程里订的，框架不摘
 *   线程池  未开始且属于该插件的任务丢掉；归属为空的宿主任务保留
 *   超时    总线回调或线程池任务超过 3 秒：插件留在列表里，状态已是 Stopped，再次卸载不再 onStop
 *   权限    认证关闭放行；无会话、操作员拒绝；管理员放行。测完恢复为关闭
 *   引擎    仿真进行中装卸普通插件；必需依赖挡住 simengine.core；卸下后旧指针作废；
 *           同一动态库留在进程里，换大小写和斜杠再装，可以再开一场
 *
 * 故意不测「在总线回调里调用 unloadPlugin」。那会让卸载等待当前回调，回调又在等卸载返回。
 * 不装 sample.echo。它的 onStart 会另开一场仿真，onStop 会走带 SHUTDOWN 的 stop()。
 */

#include "ProbeEvents.h"
#include "simapi/BusEvents.h"
#include "simapi/ISimulationControl.h"
#include "simfw/PluginManager.h"
#include "simfw/Status.h"
#include "simfw/ThreadPool.h"
#include "simlogger/SimLogger.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/stat.h>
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

bool pathExists(const std::string &path) {
#if defined(_WIN32)
    const DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES;
#else
    return ::access(path.c_str(), F_OK) == 0;
#endif
}

void removeFile(const std::string &path) {
#if defined(_WIN32)
    DeleteFileA(path.c_str());
#else
    ::unlink(path.c_str());
#endif
}

bool copyFile(const std::string &from, const std::string &to) {
#if defined(_WIN32)
    return CopyFileA(from.c_str(), to.c_str(), FALSE) != 0;
#else
    std::ifstream in(from.c_str(), std::ios::binary);
    std::ofstream out(to.c_str(), std::ios::binary);
    if ((!(in)) || (!(out))) {
        return false;
    }
    out << in.rdbuf();
    return out.good();
#endif
}

void makeDir(const std::string &path) {
#if defined(_WIN32)
    CreateDirectoryA(path.c_str(), 0);
#else
    ::mkdir(path.c_str(), 0755);  /* octal */
#endif
}

/**
 * 动态库被 LoadLibrary 占着时，不共享写的打开会失败。
 * 普通插件卸载后应能打开；仿真引擎热卸载后仍然打不开，因为库故意留在进程里。
 * 这里只尝试打开，成功就马上关掉，不写入、不删除产品动态库。
 */
bool fileWriteLocked(const std::string &path) {
#if defined(_WIN32)
    const HANDLE handle = CreateFileA(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, 0,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        return (err == ERROR_SHARING_VIOLATION) || (err == ERROR_LOCK_VIOLATION);
    }
    (void)CloseHandle(handle);
    return false;
#else
    (void)path;
    return false;
#endif
}

/** @brief 把路径的斜杠对调，并把文件名大小写翻转。Windows 上归一化后应和原路径是同一把钥匙。 */
std::string alternateLibraryPath(const std::string &path) {
    std::string out = path;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '/') {
            out[i] = '\\';
        } else if (out[i] == '\\') {
            out[i] = '/';
        } else {
            /* 其余情况保持原处理 */
        }
    }
    const std::string::size_type slash = out.find_last_of("/\\");
    const std::size_t begin = (slash == std::string::npos) ? 0 : slash + 1;
    for (std::size_t i = begin; i < out.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(out[i]);
        if ((c >= 'A') && (c <= 'Z')) {
            out[i] = static_cast<char>(c - 'A' + 'a');
        } else if ((c >= 'a') && (c <= 'z')) {
            out[i] = static_cast<char>(c - 'a' + 'A');
        } else {
            /* 其余情况保持原处理 */
        }
    }
    return out;
}

int countLines(const std::string &path) {
    std::ifstream in(path.c_str());
    int lines = 0;
    std::string line;
    while (std::getline(in, line)) {
        if ((!(line.empty())) && (line[line.size() - 1] == '\r')) {
            line.erase(line.size() - 1);
        }
        if (!(line.empty())) {
            ++lines;
        }
    }
    return lines;
}

std::map<std::string, std::string> readReport(const std::string &path) {
    std::map<std::string, std::string> out;
    std::ifstream in(path.c_str());
    std::string line;
    while (std::getline(in, line)) {
        if ((!(line.empty())) && (line[line.size() - 1] == '\r')) {
            line.erase(line.size() - 1);
        }
        const std::string::size_type eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        out[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return out;
}

int reportInt(const std::map<std::string, std::string> &report, const char *key) {
    const std::map<std::string, std::string>::const_iterator it = report.find(key);
    if (it == report.end()) {
        return -1;
    }
    return std::atoi(it->second.c_str());
}

bool contains(const std::string &text, const char *part) {
    return (part) && (text.find(part) != std::string::npos);
}

std::string joinIds(const std::vector<std::string> &ids) {
    std::ostringstream out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) {
            out << ' ';
        }
        out << ids[i];
    }
    return out.str();
}

bool listed(const simfw::PluginManager &pm, const std::string &id) {
    const std::vector<std::string> ids = pm.listLoadedPluginIds();
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == id) {
            return true;
        }
    }
    return false;
}

template <typename Fn>
Fn symbolOf(const std::string &path, const char *name) {
#if defined(_WIN32)
    HMODULE mod = GetModuleHandleA(path.c_str());
    if (!(mod)) {
        mod = GetModuleHandleA(path.substr(path.find_last_of("/\\") + 1).c_str());
    }
    if (!(mod)) {
        return 0;
    }
    return reinterpret_cast<Fn>(GetProcAddress(mod, name));
#else
    void *mod = ::dlopen(path.c_str(), (RTLD_NOLOAD) | (RTLD_LAZY));
    if (!(mod)) {
        return 0;
    }
    Fn fn = reinterpret_cast<Fn>(::dlsym(mod, name));
    (void)::dlclose(mod);
    return fn;
#endif
}

struct LoggerGuard {
    ~LoggerGuard(void) {
        if (simlogger::SimLogger::instance().isInitialized()) {
            simlogger::SimLogger::instance().shutdown();
        }
    }
};

struct Report {
    int pass;
    int fail;
    Report(void) : pass(0), fail(0) {}

    void check(bool ok, const std::string &name, const std::string &detail) {
        if (ok) {
            ++pass;
            std::cout << "  通过  " << name << "\n";
            return;
        }
        ++fail;
        std::cerr << "  失败  " << name;
        if (!(detail.empty())) {
            std::cerr << "  （" << detail << "）";
        }
        std::cerr << "\n";
    }
};

/** @brief 宿主自己的订阅和结果收集。这些订阅没有插件 id，热卸载不能把它们摘掉。 */
struct HostWatch {
    std::atomic<int> pingHits;
    std::mutex mu;
    std::vector<simapi::PluginOpResultEvent> ops;
    HostWatch(void) : pingHits(0) {}
};

struct Ctx {
    simfw::PluginManager &pm;
    Report &report;
    HostWatch &watch;
    std::string work;
    std::string probeDir;
    std::string engineDll;
    std::string heartbeatDll;
    std::string ned;
    int argc;
    char **argv;

    std::string probe(const char *file) const { return probeDir + "/" + file; }
};

void section(const char *title) { std::cout << "\n---- " << title << " ----\n"; }

std::string resultText(const simfw::Result &result) {
    std::ostringstream out;
    out << simfw::statusToString(result.status) << " " << result.message;
    return out.str();
}

void expectResult(Report &report, const char *name, const simfw::Result &result, simfw::Status status,
                  const char *snippet) {
    const bool code = result.status == status;
    const bool text = (snippet == nullptr) || (contains(result.message, snippet));
    const bool flag = result.ok() == (status == simfw::Status::Ok);
    report.check(code && text && flag, name, resultText(result));
}

void clearOps(HostWatch &watch) {
    std::lock_guard<std::mutex> lock(watch.mu);
    watch.ops.clear();
}

std::vector<simapi::PluginOpResultEvent> copyOps(HostWatch &watch) {
    std::lock_guard<std::mutex> lock(watch.mu);
    return watch.ops;
}

/** drain 把结果放进队列。后台线程或本次 flush 都会投递，这里等到条数够。 */
bool waitOps(HostWatch &watch, simfw::PluginManager &pm, std::size_t count, int timeoutMs) {
    pm.eventBus().flush();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (copyOps(watch).size() < count) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        pm.eventBus().flush();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

bool waitAtLeast(const std::atomic<int> &value, int expect, int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (value.load() < expect) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

long long elapsedMs(const std::chrono::steady_clock::time_point &start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 start)
        .count();
}

simengine::ISimulationControl *controlOf(simfw::PluginManager &pm) {
    simfw::IPlugin *plugin = pm.findPlugin("simengine.core");
    if (!(plugin)) {
        return 0;
    }
    return static_cast<simengine::ISimulationControl *>(
        plugin->queryInterface(simengine::kSimulationControlIid));
}

bool waitRunning(simengine::ISimulationControl &eng, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while ((!(eng.isRunning())) && (!(eng.isBusy()))) {
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

bool waitSimTime(simengine::ISimulationControl &eng, double atLeast, double timeoutSec) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                              std::chrono::duration<double>(timeoutSec));
    while (eng.simTimeSec() < atLeast) {
        if (!((eng.isRunning()) || (eng.isBusy()))) {
            return false;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

bool startScenario(simengine::ISimulationControl &eng, const std::string &ned, int argc, char **argv,
                   std::string *error) {
    if (!(eng.initialize(argc, argv))) {
        *error = std::string("initialize: ") + eng.lastError();
        return false;
    }
    if (!(eng.loadModels(ned))) {
        *error = std::string("loadModels: ") + eng.lastError();
        return false;
    }
    if (!(eng.setClockMode(simengine::ClockMode::Wall))) {
        *error = std::string("setClockMode: ") + eng.lastError();
        return false;
    }
    if (!(eng.setRealtimeScale(1.0))) {
        *error = std::string("setRealtimeScale: ") + eng.lastError();
        return false;
    }
    if (!(eng.startAsync("simengine.scenarios.RadarScenario", 30.0))) {
        *error = std::string("startAsync: ") + eng.lastError();
        return false;
    }
    return true;
}

bool simAlive(simengine::ISimulationControl *eng) {
    return (eng) && ((eng->isRunning()) || (eng->isBusy()));
}

/** 文件头、导出、ABI、初始化失败。这些都发生在插件进入已装载列表之前。 */
void testFiles(Ctx &ctx) {
    section("装载前检查");
    const std::string missing = ctx.work + "/no_such_plugin.dll";
    const std::string junk = ctx.work + "/not_a_plugin.dll";
    const std::string failLog = ctx.work + "/fail_init.log";
    removeFile(missing);
    removeFile(failLog);
    {
        std::ofstream out(junk.c_str(), std::ios::binary);
        out << "this is not a plugin";
    }

    // 热装载先看文件头，不会对文本去 LoadLibrary。
    expectResult(ctx.report, "不存在的文件", ctx.pm.loadPlugin(missing), simfw::Status::Failed,
                 "插件文件打不开");
    expectResult(ctx.report, "文件头不是动态库", ctx.pm.loadPlugin(junk), simfw::Status::Failed,
                 "插件文件头不符");
    simfw::CheckReport checked;
    const simfw::Result checkedJunk = ctx.pm.checkPlugin(junk, &checked);
    ctx.report.check(!(checkedJunk.ok()), "checkPlugin 同样拒绝坏文件", checkedJunk.message);
    removeFile(junk);

    const std::string empty = ctx.probe("HpEmpty.dll");
    expectResult(ctx.report, "没有插件导出", ctx.pm.loadPlugin(empty), simfw::Status::Failed,
                 "missing required exports");
    ctx.report.check(!(listed(ctx.pm, "hotplug.empty")) && ctx.pm.listLoadedPluginIds().empty(),
                     "缺少导出后列表为空", joinIds(ctx.pm.listLoadedPluginIds()));
    ctx.report.check(!(fileWriteLocked(empty)), "缺少导出的库已经释放", empty);

    // ABI 不符返回 VersionMismatch，不是 Failed。实例不会创建。
    const std::string badAbi = ctx.probe("HpBadAbi.dll");
    expectResult(ctx.report, "ABI 不一致", ctx.pm.loadPlugin(badAbi), simfw::Status::VersionMismatch,
                 "插件校验失败");
    ctx.report.check(!(listed(ctx.pm, "hotplug.badabi")), "ABI 不符不会留在列表", "");
    ctx.report.check(!(fileWriteLocked(badAbi)), "ABI 不符的库已经释放", badAbi);

    const std::string failDll = ctx.probe("HpFailInit.dll");
    expectResult(ctx.report, "onInit 失败第一次", ctx.pm.loadPlugin(failDll), simfw::Status::Failed,
                 "初始化被拒绝");
    expectResult(ctx.report, "onInit 失败可以再试一次", ctx.pm.loadPlugin(failDll), simfw::Status::Failed,
                 "初始化被拒绝");
    ctx.report.check(countLines(failLog) == 2, "失败插件被卸掉后又装入，onInit 走了两次",
                     "行数=" + std::to_string(countLines(failLog)));
    ctx.report.check(!(listed(ctx.pm, "hotplug.failinit")), "初始化失败不留在列表", "");
    ctx.report.check(!(fileWriteLocked(failDll)), "初始化失败后动态库已释放", failDll);

    const std::string plain = ctx.probe("HpPlain.dll");
    const std::string any = ctx.probe("HpAny.dll");
    expectResult(ctx.report, "构建类型 Any 可以装", ctx.pm.loadPlugin(any), simfw::Status::Ok, 0);
    expectResult(ctx.report, "普通探针可以装", ctx.pm.loadPlugin(plain), simfw::Status::Ok, 0);
    ctx.report.check(ctx.pm.pluginState("hotplug.plain") == simfw::PluginState::Running,
                     "装载后状态是 Running", "");
    ctx.report.check(ctx.pm.pluginState("no.such") == simfw::PluginState::Discovered,
                     "没装过的 id 状态是 Discovered", "");
    const std::vector<std::string> started = ctx.pm.listPluginIds();
    ctx.report.check(started.size() == 2 && started[0] == "hotplug.any" && started[1] == "hotplug.plain",
                     "启动顺序按装载先后", joinIds(started));
    const std::vector<std::string> loaded = ctx.pm.listLoadedPluginIds();
    ctx.report.check(loaded.size() == 2 && loaded[0] == "hotplug.any" && loaded[1] == "hotplug.plain",
                     "已装载列表按 id 字典序", joinIds(loaded));

    expectResult(ctx.report, "同一 id 不能装两份", ctx.pm.loadPlugin(plain), simfw::Status::AlreadyExists,
                 "duplicate plugin id");
    ctx.report.check(ctx.pm.pluginState("hotplug.plain") == simfw::PluginState::Running,
                     "重复装载失败后原来的还在跑", "");
    expectResult(ctx.report, "卸载参数要用插件 id", ctx.pm.unloadPlugin("HpPlain.dll"),
                 simfw::Status::NotFound, "plugin not found");

    const std::string copy = ctx.work + "/HpPlain_copy.dll";
    removeFile(copy);
    // 先卸掉正本，再装副本。副本卸载后文件必须解锁，这是普通插件和仿真引擎的差别。
    expectResult(ctx.report, "卸下 Any", ctx.pm.unloadPlugin("hotplug.any"), simfw::Status::Ok, 0);
    expectResult(ctx.report, "卸下正本", ctx.pm.unloadPlugin("hotplug.plain"), simfw::Status::Ok, 0);
    ctx.report.check(copyFile(plain, copy), "复制一份普通插件", copy);
    expectResult(ctx.report, "装上副本", ctx.pm.loadPlugin(copy), simfw::Status::Ok, 0);
    ctx.report.check(fileWriteLocked(copy), "装载中的普通插件文件被占用", copy);
    expectResult(ctx.report, "卸下副本", ctx.pm.unloadPlugin("hotplug.plain"), simfw::Status::Ok, 0);
    ctx.report.check(!(fileWriteLocked(copy)), "普通插件卸载后文件解锁", copy);
    removeFile(copy);
    ctx.report.check(ctx.pm.listLoadedPluginIds().empty(), "文件检查结束时没有残留",
                     joinIds(ctx.pm.listLoadedPluginIds()));
}

/** 可选依赖不挡卸载；必需依赖让卸载直接失败，被依赖的插件保持原样。 */
void testDependencies(Ctx &ctx) {
    section("依赖");
    const std::string plain = ctx.probe("HpPlain.dll");
    const std::string optional = ctx.probe("HpOptional.dll");
    const std::string required = ctx.probe("HpRequired.dll");
    const std::string requireCore = ctx.probe("HpRequireCore.dll");

    expectResult(ctx.report, "可选依赖缺少底座仍能装", ctx.pm.loadPlugin(optional), simfw::Status::Ok, 0);
    expectResult(ctx.report, "卸下可选依赖", ctx.pm.unloadPlugin("hotplug.optional"), simfw::Status::Ok, 0);
    expectResult(ctx.report, "必需依赖缺少底座", ctx.pm.loadPlugin(required), simfw::Status::DependencyMissing,
                 "missing dependency hotplug.plain");
    ctx.report.check(!(listed(ctx.pm, "hotplug.required")), "缺依赖时依赖方不留下", "");

    // 仿真引擎还没装。这条和后面「仿真进行中被挡住」是同一条规则，先在空列表上确认。
    expectResult(ctx.report, "引擎还没装时，依赖它的探针装不上", ctx.pm.loadPlugin(requireCore),
                 simfw::Status::DependencyMissing, "missing dependency simengine.core");

    expectResult(ctx.report, "装上底座", ctx.pm.loadPlugin(plain), simfw::Status::Ok, 0);
    expectResult(ctx.report, "再装必需依赖方", ctx.pm.loadPlugin(required), simfw::Status::Ok, 0);
    expectResult(ctx.report, "底座仍被必需依赖引用", ctx.pm.unloadPlugin("hotplug.plain"), simfw::Status::Busy,
                 "plugin still required by hotplug.required");
    ctx.report.check(ctx.pm.pluginState("hotplug.plain") == simfw::PluginState::Running &&
                         ctx.pm.pluginState("hotplug.required") == simfw::PluginState::Running,
                     "Busy 之后双方都还在跑", "");
    expectResult(ctx.report, "先卸依赖方", ctx.pm.unloadPlugin("hotplug.required"), simfw::Status::Ok, 0);
    expectResult(ctx.report, "再卸底座", ctx.pm.unloadPlugin("hotplug.plain"), simfw::Status::Ok, 0);

    expectResult(ctx.report, "再次装上底座", ctx.pm.loadPlugin(plain), simfw::Status::Ok, 0);
    expectResult(ctx.report, "装上可选依赖", ctx.pm.loadPlugin(optional), simfw::Status::Ok, 0);
    expectResult(ctx.report, "可选依赖不挡住底座卸载", ctx.pm.unloadPlugin("hotplug.plain"), simfw::Status::Ok,
                 0);
    ctx.report.check(listed(ctx.pm, "hotplug.optional") && !(listed(ctx.pm, "hotplug.plain")),
                     "底座已卸，可选依赖还在", joinIds(ctx.pm.listLoadedPluginIds()));
    expectResult(ctx.report, "卸下可选依赖", ctx.pm.unloadPlugin("hotplug.optional"), simfw::Status::Ok, 0);
    ctx.report.check(ctx.pm.listLoadedPluginIds().empty(), "依赖检查结束时没有残留",
                     joinIds(ctx.pm.listLoadedPluginIds()));
}

/**
 * 和 SimHost 主循环同一份约定：订阅里只入队，drainHotplug 才真正装卸并发布结果。
 * 插件侧用环境变量拿到路径，只 publish，不调用 PluginManager。
 */
void testBus(Ctx &ctx) {
    section("总线入队");
    const std::string plain = ctx.probe("HpPlain.dll");
    ctx.report.check(ctx.pm.drainHotplug() == 0, "空队列 drain 返回 0", "");

    clearOps(ctx.watch);
    ctx.pm.enqueueLoad(101, plain);
    ctx.report.check(ctx.pm.findPlugin("hotplug.plain") == nullptr, "入队后还没装", "");
    ctx.pm.enqueueUnload(102, "no.such.plugin");
    ctx.report.check(ctx.pm.drainHotplug() == 2, "一次 drain 按顺序处理两条", "");
    ctx.report.check(waitOps(ctx.watch, ctx.pm, 2, 1000), "两条结果都到了", "");
    const std::vector<simapi::PluginOpResultEvent> batch = copyOps(ctx.watch);
    if (batch.size() >= 2) {
        ctx.report.check(batch[0].requestId == 101 && batch[0].action == "load" && batch[0].ok &&
                             (batch[0].status == static_cast<int>(simfw::Status::Ok)) && 
                             contains(batch[0].message, "已装载"),
                         "装载结果带回请求号", batch[0].message);
        ctx.report.check(batch[1].requestId == 102 && batch[1].action == "unload" && !(batch[1].ok) &&
                             (batch[1].status == static_cast<int>(simfw::Status::NotFound)) && 
                             contains(batch[1].message, "plugin not found"),
                         "失败也会发布结果", batch[1].message);
    } else {
        ctx.report.check(false, "结果条数不足", std::to_string(batch.size()));
    }
    ctx.report.check(ctx.pm.pluginState("hotplug.plain") == simfw::PluginState::Running,
                     "drain 之后普通探针在跑", "");

    clearOps(ctx.watch);
    ctx.pm.enqueueLoad(103, plain);
    ctx.pm.drainHotplug();
    waitOps(ctx.watch, ctx.pm, 1, 1000);
    const std::vector<simapi::PluginOpResultEvent> duplicate = copyOps(ctx.watch);
    ctx.report.check(!(duplicate.empty()) && !(duplicate[0].ok) &&
                         duplicate[0].status == static_cast<int>(simfw::Status::AlreadyExists),
                     "经队列重复装载得到 AlreadyExists",
                     duplicate.empty() ? std::string() : duplicate[0].message);
    expectResult(ctx.report, "卸下队列装上的探针", ctx.pm.unloadPlugin("hotplug.plain"), simfw::Status::Ok,
                 0);

    {
        // 插件只能看到 IPluginContext。把待装路径写在宿主目录，避免走环境变量。
        std::ofstream out((ctx.work + "/next_load.txt").c_str(), (std::ios::binary) | (std::ios::trunc));
        out << plain;
    }
    clearOps(ctx.watch);
    const simfw::Result requester = ctx.pm.loadPlugin(ctx.probe("HpRequester.dll"));
    expectResult(ctx.report, "装上只会发请求的探针", requester, simfw::Status::Ok, 0);
    if (requester.ok()) {
        ctx.report.check(ctx.pm.pluginState("hotplug.requester") == simfw::PluginState::Running &&
                             ctx.pm.findPlugin("hotplug.plain") == nullptr,
                         "请求发出时目标还没装", "");
        // 先让宿主订阅把请求入队，再在本线程 drain。这就是 SimHost 主循环做的事。
        ctx.pm.eventBus().flush();
        ctx.report.check(ctx.pm.drainHotplug() == 1, "插件发出的请求被取到", "");
        ctx.report.check(waitOps(ctx.watch, ctx.pm, 1, 1000), "插件请求的结果到了", "");
        const std::vector<simapi::PluginOpResultEvent> fromPlugin = copyOps(ctx.watch);
        ctx.report.check(!(fromPlugin.empty()) && fromPlugin[0].requestId == 42 && fromPlugin[0].ok &&
                             fromPlugin[0].action == "load",
                         "请求号 42 原样带回",
                         fromPlugin.empty() ? std::string() : fromPlugin[0].message);
        ctx.report.check(ctx.pm.pluginState("hotplug.plain") == simfw::PluginState::Running,
                         "宿主 drain 之后目标已运行", "");
        ctx.pm.unloadPlugin("hotplug.plain");
        ctx.pm.unloadPlugin("hotplug.requester");
    }
    removeFile(ctx.work + "/next_load.txt");
    ctx.report.check(ctx.pm.listLoadedPluginIds().empty(), "总线检查结束时没有残留",
                     joinIds(ctx.pm.listLoadedPluginIds()));
}

/**
 * onInit 里的订阅算在插件头上。自己创建的线程没有激活范围，框架不摘，插件必须在 onUnload 里自己退。
 * 报告文件在 onUnload 里写成，因为普通插件随后会 FreeLibrary，静态变量不能再读。
 */
void testOwnership(Ctx &ctx) {
    section("订阅归属");
    const int baseline = ctx.pm.eventBus().subscriptionCount();
    const int pingBefore = ctx.watch.pingHits.load();
    removeFile(ctx.work + "/owned_report.txt");
    removeFile(ctx.work + "/raw_report.txt");

    expectResult(ctx.report, "装上会在 onInit 订阅的探针", ctx.pm.loadPlugin(ctx.probe("HpOwned.dll")),
                 simfw::Status::Ok, 0);
    ctx.report.check(ctx.pm.eventBus().subscriptionCount() == baseline + 1, "装载后订阅加一",
                     std::to_string(ctx.pm.eventBus().subscriptionCount()));
    ctx.pm.eventBus().publish(hotplug::Ping());
    ctx.pm.eventBus().flush();
    ctx.report.check(waitAtLeast(ctx.watch.pingHits, pingBefore + 1, 1000), "宿主和插件都收得到", "");

    expectResult(ctx.report, "卸下带归属订阅的探针", ctx.pm.unloadPlugin("hotplug.owned"), simfw::Status::Ok,
                 0);
    const std::map<std::string, std::string> owned = readReport(ctx.work + "/owned_report.txt");
    ctx.report.check(reportInt(owned, "hits") >= 1 && reportInt(owned, "stops") == 1, "onInit 订阅收到过消息",
                     "hits=" + std::to_string(reportInt(owned, "hits")));
    ctx.report.check(reportInt(owned, "subs") == baseline, "框架在 onUnload 之前已摘掉插件订阅",
                     "subs=" + std::to_string(reportInt(owned, "subs")) + " 基线=" + std::to_string(baseline));
    const int pingAfterUnload = ctx.watch.pingHits.load();
    ctx.pm.eventBus().publish(hotplug::Ping());
    ctx.pm.eventBus().flush();
    ctx.report.check(waitAtLeast(ctx.watch.pingHits, pingAfterUnload + 1, 1000),
                     "卸载后再发，只有宿主订阅还在", "");

    expectResult(ctx.report, "装上在自建线程里订阅的探针", ctx.pm.loadPlugin(ctx.probe("HpRaw.dll")),
                 simfw::Status::Ok, 0);
    ctx.report.check(ctx.pm.eventBus().subscriptionCount() == baseline + 1, "自建线程的订阅也挂上了",
                     std::to_string(ctx.pm.eventBus().subscriptionCount()));
    ctx.pm.eventBus().publish(hotplug::RawPing());
    ctx.pm.eventBus().flush();
    expectResult(ctx.report, "卸下自建线程订阅的探针", ctx.pm.unloadPlugin("hotplug.raw"), simfw::Status::Ok,
                 0);
    const std::map<std::string, std::string> raw = readReport(ctx.work + "/raw_report.txt");
    ctx.report.check(reportInt(raw, "ownerEmpty") == 1, "自建线程上的当前插件 id 是空的", "");
    ctx.report.check(reportInt(raw, "hits") >= 1, "这条订阅在卸载前收到过消息", "");
    ctx.report.check(reportInt(raw, "subs") == baseline + 1, "框架没有摘掉自建线程上的订阅",
                     "subs=" + std::to_string(reportInt(raw, "subs")) + " 基线=" + std::to_string(baseline));
    ctx.report.check(ctx.pm.eventBus().subscriptionCount() == baseline,
                     "插件在 onUnload 里自己退订，避免释放动态库后留下回调",
                     std::to_string(ctx.pm.eventBus().subscriptionCount()));
}

/**
 * 占满工人后再排队的插件任务应被丢掉。
 * 测试线程另交一个任务，归属是空的，卸载不能把它一起丢掉。
 */
void testPoolDrop(Ctx &ctx) {
    section("线程池任务归属");
    removeFile(ctx.work + "/pool_drop_report.txt");
    expectResult(ctx.report, "装上占满线程池的探针", ctx.pm.loadPlugin(ctx.probe("HpPoolDrop.dll")),
                 simfw::Status::Ok, 0);

    std::atomic<int> hostRan(0);
    std::future<void> hostTask = simfw::defaultThreadPool().submit([&hostRan](void) { hostRan.store(1); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ctx.report.check(hostRan.load() == 0, "宿主任务还排在占用着的工人后面", "");

    std::cout << "  …卸载会等正在执行的占用任务，大约 2 秒\n";
    expectResult(ctx.report, "卸下时丢掉未开始的插件任务", ctx.pm.unloadPlugin("hotplug.pooldrop"),
                 simfw::Status::Ok, 0);
    const std::map<std::string, std::string> report = readReport(ctx.work + "/pool_drop_report.txt");
    ctx.report.check(reportInt(report, "entered") >= 2 && reportInt(report, "markers") == 0,
                     "未开始的计数任务没有执行",
                     "entered=" + std::to_string(reportInt(report, "entered")) +
                         " markers=" + std::to_string(reportInt(report, "markers")));
    bool hostOk = false;
    std::string hostDetail;
    try {
        hostTask.get();
        hostOk = hostRan.load() == 1;
    } catch (const std::future_error &ex) {
        hostDetail = ex.what();
    }
    ctx.report.check(hostOk, "归属为空的宿主任务没有被丢掉", hostDetail);
}

/**
 * 回调或任务超过 3 秒时卸载失败。实例还在，onStop 已经调用过，再卸一次不能再调用 onStop。
 * 总线这条必须等后台线程进入回调后再卸。flush 会把回调抢到本线程，测不到超时。
 */
void testBusTimeout(Ctx &ctx) {
    section("总线回调超时");
    removeFile(ctx.work + "/bus_block_report.txt");
    const std::string dll = ctx.probe("HpBusBlock.dll");
    expectResult(ctx.report, "装上会堵住总线回调的探针", ctx.pm.loadPlugin(dll), simfw::Status::Ok, 0);

    typedef int (*IntFn)(void);
    IntFn entered = symbolOf<IntFn>(dll, "hotplug_bus_entered");
    IntFn done = symbolOf<IntFn>(dll, "hotplug_bus_done");
    IntFn stops = symbolOf<IntFn>(dll, "hotplug_bus_stops");
    ctx.report.check(entered && done && stops, "能读到超时探针的计数", dll);
    if ((!(entered)) || (!(done)) || (!(stops))) {
        ctx.pm.unloadPlugin("hotplug.busblock");
        return;
    }

    ctx.pm.eventBus().publish(hotplug::Block());
    const auto waitEnter = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((entered() == 0) && (std::chrono::steady_clock::now() < waitEnter)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (entered() == 0) {
        ctx.report.check(false, "后台线程没有进入长时间回调", "");
        // 回调还在队列里。flush 让它在本线程跑完，避免后面的卸载被它拖进超时。
        ctx.pm.eventBus().flush();
        ctx.pm.unloadPlugin("hotplug.busblock");
        return;
    }

    std::cout << "  …回调睡眠 5 秒，卸载应在约 3 秒时返回\n";
    const auto started = std::chrono::steady_clock::now();
    const simfw::Result timed = ctx.pm.unloadPlugin("hotplug.busblock");
    const long long cost = elapsedMs(started);
    expectResult(ctx.report, "总线回调未结束时卸载超时", timed, simfw::Status::Timeout,
                 "尚不具备安全卸载条件");
    ctx.report.check(cost >= 2500 && cost < 8000, "超时大约是 3 秒而不是立刻返回",
                     std::to_string(cost) + " 毫秒");
    ctx.report.check(ctx.pm.findPlugin("hotplug.busblock") != nullptr, "超时后插件仍在列表", "");
    ctx.report.check(ctx.pm.pluginState("hotplug.busblock") == simfw::PluginState::Stopped,
                     "onStop 已经调用，状态是 Stopped", "");
    ctx.report.check(stops() == 1 && done() == 0, "第一次卸载调用了一次 onStop，回调还没结束",
                     "stops=" + std::to_string(stops()) + " done=" + std::to_string(done()));

    const auto waitDone = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while ((done() == 0) && (std::chrono::steady_clock::now() < waitDone)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ctx.report.check(done() == 1 && stops() == 1, "回调结束后 onStop 次数仍然是 1",
                     "stops=" + std::to_string(stops()));
    expectResult(ctx.report, "再次卸载不再调用 onStop 并成功", ctx.pm.unloadPlugin("hotplug.busblock"),
                 simfw::Status::Ok, 0);
    const std::map<std::string, std::string> report = readReport(ctx.work + "/bus_block_report.txt");
    ctx.report.check(reportInt(report, "stops") == 1 && reportInt(report, "done") == 1,
                     "整个过程 onStop 只发生一次", "stops=" + std::to_string(reportInt(report, "stops")));
    ctx.report.check(ctx.pm.findPlugin("hotplug.busblock") == nullptr, "第二次卸载后插件不在了", "");

    const int ping = ctx.watch.pingHits.load();
    ctx.pm.eventBus().publish(hotplug::Ping());
    ctx.pm.eventBus().flush();
    ctx.report.check(waitAtLeast(ctx.watch.pingHits, ping + 1, 1000), "超时之后总线仍能投递宿主订阅", "");
    std::future<int> again = simfw::defaultThreadPool().submit([](void) { return 11; });
    ctx.report.check(again.get() == 11, "超时之后线程池仍接受宿主任务", "");
}

/** 和总线超时同一条规则，等的是已经在跑的线程池任务，不是队列里还没开始的任务。 */
void testPoolTimeout(Ctx &ctx) {
    section("线程池任务超时");
    removeFile(ctx.work + "/pool_block_report.txt");
    const std::string dll = ctx.probe("HpPoolBlock.dll");
    expectResult(ctx.report, "装上会占住线程池任务的探针", ctx.pm.loadPlugin(dll), simfw::Status::Ok, 0);
    typedef int (*IntFn)(void);
    IntFn done = symbolOf<IntFn>(dll, "hotplug_pool_done");
    IntFn stops = symbolOf<IntFn>(dll, "hotplug_pool_stops");
    ctx.report.check((done) && (stops) && (done() == 0), "任务已经开始并且还没结束", dll);
    if ((!(done)) || (!(stops))) {
        ctx.pm.unloadPlugin("hotplug.poolblock");
        return;
    }

    std::cout << "  …任务睡眠 5 秒，卸载应在约 3 秒时返回\n";
    const auto started = std::chrono::steady_clock::now();
    const simfw::Result timed = ctx.pm.unloadPlugin("hotplug.poolblock");
    const long long cost = elapsedMs(started);
    expectResult(ctx.report, "线程池任务未结束时卸载超时", timed, simfw::Status::Timeout,
                 "尚不具备安全卸载条件");
    ctx.report.check((cost >= 2500) && (cost < 8000), "线程池超时大约是 3 秒", std::to_string(cost) + " 毫秒");
    ctx.report.check(ctx.pm.findPlugin("hotplug.poolblock") != nullptr &&
                         (ctx.pm.pluginState("hotplug.poolblock") == simfw::PluginState::Stopped) && 
                         stops() == 1,
                     "超时后实例还在，onStop 只调用了一次", "stops=" + std::to_string(stops()));

    const auto waitDone = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while ((done() == 0) && (std::chrono::steady_clock::now() < waitDone)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    expectResult(ctx.report, "任务结束后再次卸载成功", ctx.pm.unloadPlugin("hotplug.poolblock"),
                 simfw::Status::Ok, 0);
    const std::map<std::string, std::string> report = readReport(ctx.work + "/pool_block_report.txt");
    ctx.report.check(reportInt(report, "stops") == 1, "再次卸载没有第二次 onStop",
                     "stops=" + std::to_string(reportInt(report, "stops")));
}

/**
 * 仿真进行中：普通插件可装卸且仿真继续；必需依赖挡住引擎；
 * 热卸载停掉这场仿真，旧的控制指针作废；动态库仍被占用；换一种路径写法可以再开一场。
 */
void testEngine(Ctx &ctx) {
    section("仿真进行中装卸");
    expectResult(ctx.report, "装上仿真引擎", ctx.pm.loadPlugin(ctx.engineDll), simfw::Status::Ok, 0);
    simengine::ISimulationControl *eng = controlOf(ctx.pm);
    ctx.report.check(eng != nullptr, "取出仿真控制接口", "");
    if (!(eng)) {
        ctx.pm.unloadPlugin("simengine.core");
        return;
    }
    std::string error;
    const bool started = (startScenario(*eng, ctx.ned, ctx.argc, ctx.argv, &error)) && (waitRunning(*eng, 8.0)) && 
                         waitSimTime(*eng, 0.5, 8.0);
    ctx.report.check(started, "第一场仿真时间往前走",
                     started ? ("simTime=" + std::to_string(eng->simTimeSec())) : error);
    if (!(started)) {
        eng = nullptr;
        ctx.pm.unloadPlugin("simengine.core");
        return;
    }
    const double firstTime = eng->simTimeSec();
    std::cout << "  …第一场 simTime=" << firstTime << "\n";
    ctx.report.check(fileWriteLocked(ctx.engineDll), "运行中的仿真引擎文件被占用", ctx.engineDll);

    const int subsBeforeHeartbeat = ctx.pm.eventBus().subscriptionCount();
    expectResult(ctx.report, "仿真进行中装上心跳插件", ctx.pm.loadPlugin(ctx.heartbeatDll), simfw::Status::Ok,
                 0);
    ctx.report.check(simAlive(eng) && eng->simTimeSec() + 0.001 >= firstTime, "装卸心跳插件时仿真没有停",
                     "simTime=" + std::to_string(eng->simTimeSec()));
    expectResult(ctx.report, "仿真进行中卸下心跳插件", ctx.pm.unloadPlugin("test.heartbeat.a"),
                 simfw::Status::Ok, 0);
    ctx.report.check(ctx.pm.eventBus().subscriptionCount() == subsBeforeHeartbeat,
                     "心跳插件的订阅已摘掉", std::to_string(ctx.pm.eventBus().subscriptionCount()));
    ctx.report.check(simAlive(eng), "卸下心跳插件后仿真仍在跑", "");

    expectResult(ctx.report, "用文件名卸仿真引擎会被拒绝", ctx.pm.unloadPlugin("SimEnginePlugin.dll"),
                 simfw::Status::NotFound, "plugin not found");
    ctx.report.check(simAlive(eng), "错误的卸载参数没有停下仿真", "");

    expectResult(ctx.report, "仿真进行中装上依赖引擎的探针", ctx.pm.loadPlugin(ctx.probe("HpRequireCore.dll")),
                 simfw::Status::Ok, 0);
    const simfw::Result blocked = ctx.pm.unloadPlugin("simengine.core");
    expectResult(ctx.report, "依赖还在时不能卸仿真引擎", blocked, simfw::Status::Busy,
                 "plugin still required by hotplug.requirecore");
    const bool stillThere = (blocked.status == simfw::Status::Busy) && (simAlive(eng)) && 
                            (listed(ctx.pm, "simengine.core")) && (listed(ctx.pm, "hotplug.requirecore"));
    ctx.report.check(stillThere, "Busy 之后仿真和两个插件都还在",
                     stillThere ? ("simTime=" + std::to_string(eng->simTimeSec())) : blocked.message);
    if (!(stillThere)) {
        eng = nullptr;
        if (ctx.pm.findPlugin("hotplug.requirecore")) {
            ctx.pm.unloadPlugin("hotplug.requirecore");
        }
        if (ctx.pm.findPlugin("simengine.core")) {
            ctx.pm.unloadPlugin("simengine.core");
        }
        return;
    }
    expectResult(ctx.report, "先卸掉依赖引擎的探针", ctx.pm.unloadPlugin("hotplug.requirecore"),
                 simfw::Status::Ok, 0);
    ctx.report.check(simAlive(eng), "卸掉依赖方后仿真仍在跑", "");

    const int pingBefore = ctx.watch.pingHits.load();
    const void *oldControl = eng;
    expectResult(ctx.report, "仿真进行中卸下仿真引擎", ctx.pm.unloadPlugin("simengine.core"),
                 simfw::Status::Ok, 0);
    eng = nullptr;  // 旧指针已经作废，后面只使用重新 findPlugin 得到的指针
    ctx.report.check(ctx.pm.findPlugin("simengine.core") == nullptr, "卸下后 findPlugin 为空", "");
    ctx.report.check(fileWriteLocked(ctx.engineDll), "热卸载后仿真引擎文件仍然被占用", ctx.engineDll);
    ctx.pm.eventBus().publish(hotplug::Ping());
    ctx.pm.eventBus().flush();
    ctx.report.check(waitAtLeast(ctx.watch.pingHits, pingBefore + 1, 1000),
                     "卸下引擎不会摘掉宿主自己的订阅", "");
    (void)oldControl;

    const std::string againPath = alternateLibraryPath(ctx.engineDll);
    std::cout << "  …用另一种路径写法再装: " << againPath << "\n";
    expectResult(ctx.report, "同一库换斜杠和大小写后再装", ctx.pm.loadPlugin(againPath), simfw::Status::Ok, 0);
    eng = controlOf(ctx.pm);
    std::string secondError;
    const bool second = eng && startScenario(*eng, ctx.ned, ctx.argc, ctx.argv, &secondError) &&
                        (waitRunning(*eng, 8.0)) && (waitSimTime(*eng, 0.5, 8.0));
    ctx.report.check(second, "再装之后新的一场仿真能跑起来",
                     second ? ("simTime=" + std::to_string(eng->simTimeSec())) : secondError);
    if ((eng) && (oldControl == static_cast<const void *>(eng))) {
        std::cout << "  说明  新实例地址和旧实例相同，分配器复用了这块内存。中间 findPlugin 已经是空的。\n";
    }
    if (!(second)) {
        eng = nullptr;
        ctx.pm.unloadPlugin("simengine.core");
        return;
    }
    std::cout << "  …第二场 simTime=" << eng->simTimeSec() << "\n";
    eng = nullptr;
    expectResult(ctx.report, "第二场进行中再次卸下仿真引擎", ctx.pm.unloadPlugin("simengine.core"),
                 simfw::Status::Ok, 0);
    ctx.report.check(ctx.pm.findPlugin("simengine.core") == nullptr, "第二次卸载后引擎不在列表", "");
    ctx.report.check(fileWriteLocked(ctx.engineDll), "再次卸载后文件仍被占用，要等进程退出", ctx.engineDll);
    ctx.report.check(ctx.pm.listLoadedPluginIds().empty(), "仿真检查结束时没有残留插件",
                     joinIds(ctx.pm.listLoadedPluginIds()));
}

}  // namespace

int main(int argc, char **argv) {
    setupConsoleUtf8();
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    const auto started = std::chrono::steady_clock::now();

    LoggerGuard loggerGuard;
    const std::string exeDir = executableDir();
    const std::string productRoot = dirnameOf(exeDir);
    const std::string work = exeDir + "/hotplug_work";
    makeDir(work);

    // 具名对象，不能绑在临时量上。析构时先拆 PluginManager，HostWatch 和日志还要活着。
    Report report;
    HostWatch watch;
    simfw::PluginManager pm;
    Ctx ctx{pm,
            report,
            watch,
            work,
            HOTPLUG_PROBE_DIR,
            exeDir + "/plugins/SimEnginePlugin.dll",
            exeDir + "/plugins/TestHeartbeatAPlugin.dll",
            productRoot + "/config/ned",
            argc,
            argv};

    std::cout << "======== 插件热插拔回归 ========\n"
              << "  探针目录: " << ctx.probeDir << "\n"
              << "  引擎    : " << ctx.engineDll << "\n"
              << "  NED     : " << ctx.ned << "\n";

    const char *needed[14] = {"HpPlain.dll",     "HpOptional.dll", "HpRequired.dll", "HpRequireCore.dll",
                            "HpBadAbi.dll",    "HpAny.dll",      "HpFailInit.dll", "HpEmpty.dll",
                            "HpOwned.dll",     "HpRaw.dll",      "HpPoolDrop.dll", "HpBusBlock.dll",
                            "HpPoolBlock.dll", "HpRequester.dll"};
    bool ready = (pathExists(ctx.engineDll)) && (pathExists(ctx.heartbeatDll)) && (pathExists(ctx.ned));
    for (std::size_t i = 0; i < sizeof(needed) / sizeof(needed[0]); ++i) {
        if (!(pathExists(ctx.probe(needed[i])))) {
            std::cerr << "缺少探针 " << ctx.probe(needed[i]) << "\n";
            ready = false;
        }
    }
    if (!(ready)) {
        std::cerr << "缺少探针、仿真引擎或 NED，没有开始测试。\n";
        return 1;
    }

    simlogger::LoggerConfig logConfig;
    logConfig.logDirectory = productRoot + "/config/logs";
    logConfig.fileEnabled = true;
    logConfig.consoleEnabled = false;
    logConfig.indexEnabled = false;
    simlogger::SimLogger::instance().initialize(logConfig);

    ctx.pm.setHostDirectory(work);
    ctx.pm.setHostArguments(argc, argv);

    // 与 SimHost::main 相同：回调里只入队。测试在需要时自己调用 drainHotplug。
    // 回调抓住具名对象，不抓住 Ctx。Ctx 先析构时，这些订阅还要能用。
    pm.eventBus().subscribe<simapi::PluginLoadRequest>([&pm](const simapi::PluginLoadRequest &ev) {
        pm.enqueueLoad(ev.requestId, ev.path);
    });
    pm.eventBus().subscribe<simapi::PluginUnloadRequest>(
        [&pm](const simapi::PluginUnloadRequest &ev) { pm.enqueueUnload(ev.requestId, ev.pluginId); });
    pm.eventBus().subscribe<simapi::PluginOpResultEvent>([&watch](const simapi::PluginOpResultEvent &ev) {
        std::lock_guard<std::mutex> lock(watch.mu);
        watch.ops.push_back(ev);
    });
    pm.eventBus().subscribe<hotplug::Ping>([&watch](const hotplug::Ping &) { watch.pingHits.fetch_add(1); });

    testFiles(ctx);
    testDependencies(ctx);
    testBus(ctx);
    testOwnership(ctx);
    testPoolDrop(ctx);
    testBusTimeout(ctx);
    testPoolTimeout(ctx);
    testEngine(ctx);

    // 进程退出路径：对仍映射着的仿真引擎做一次运行时释放，并且仍然不 FreeLibrary。
    ctx.pm.unloadAll();

    std::cout << "\n通过 " << ctx.report.pass << "  失败 " << ctx.report.fail << "  用时 "
              << elapsedMs(started) << " 毫秒\n";
    if (ctx.report.fail == 0) {
        std::cout << "通过。\n";
        return 0;
    }
    std::cerr << "未通过。\n";
    return 1;
}
