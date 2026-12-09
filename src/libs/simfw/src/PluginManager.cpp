/**
 * @file PluginManager.cpp
 * @brief 插件管理器实现（给 C++ 新手）
 *
 * 装载目录的大流程：
 *   1. discoverDirectory   找出所有 .dll
 *   2. 对每个 dll：LoadLibrary → 读清单 → 插件校验（此时还不 onInit）
 *   3. resolveLoadOrder    依赖解析（缺依赖、版本过低、有环都失败）
 *   4. 按依赖顺序 onLoad、onInit，再按同一顺序 onStart
 *   若中途失败：已创建的插件按相反顺序 stop/unload
 *   卸载时打一条状态诊断：订阅数、排队任务。
 *   普通插件 FreeLibrary。仿真引擎插件只销毁实例，动态库留在进程里，便于再装。
 *   进程退出时才对仿真引擎做最后一次运行时释放，并且仍然不 FreeLibrary。
 */

#include "simfw/PluginManager.h"
#include "simfw/PluginScope.h"
#include "simfw/ThreadPool.h"
#include "simapi/BusEvents.h"
#include "simauth/AuthService.h"
#include "simlogger/SimLogger.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <queue>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

namespace simfw {
namespace {

/** @brief 判断字符串是否以 suffix 结尾。 */
bool endsWith(const std::string &s, const std::string &suffix) {
    if (s.size() < suffix.size()) {
        return false;
    }
    return s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/** @brief 往检查报告里追加一项。 */
void addCheck(CheckReport *r, const std::string &name, const std::string &expected,
              const std::string &actual, bool passed) {
    CheckItem item;
    item.name = name;
    item.expected = expected;
    item.actual = actual;
    item.passed = passed;
    r->items.push_back(item);
    if (!passed) {
        r->passed = false;
    }
}

/**
 * @brief 文件完整性：只看文件头，不计算哈希。
 * Windows 上插件应是 MZ（PE），其它系统应是 ELF。
 */
Result checkPluginFile(const std::string &path, CheckReport *report) {
    std::ifstream in(path.c_str(), std::ios::in | std::ios::binary);
    if (!in) {
        addCheck(report, "fileIntegrity", "可读的动态库", "打不开", false);
        return Result::error(Status::Failed, "插件文件打不开: " + path);
    }
    char magic[4];
    magic[0] = magic[1] = magic[2] = magic[3] = '\0';
    in.read(magic, 4);
#if defined(_WIN32)
    const bool ok = in.gcount() >= 2 && magic[0] == 'M' && magic[1] == 'Z';
    const char *expect = "MZ";
    const char *actual = ok ? "MZ" : "不是 MZ";
#else
    const bool ok = in.gcount() >= 4 &&
                    static_cast<unsigned char>(magic[0]) == 0x7f && magic[1] == 'E' &&
                    magic[2] == 'L' && magic[3] == 'F';
    const char *expect = "ELF";
    const char *actual = ok ? "ELF" : "不是 ELF";
#endif
    addCheck(report, "fileIntegrity", expect, actual, ok);
    if (!ok) {
        return Result::error(Status::Failed, "插件文件头不符: " + path);
    }
    return Result::success();
}

typedef void (*ReleaseRuntimeFn)();
typedef int (*KeepMappedFn)();

void callReleaseRuntime(DynamicLibrary *lib) {
    if (!lib) {
        return;
    }
    ReleaseRuntimeFn fn = reinterpret_cast<ReleaseRuntimeFn>(lib->symbol("simfw_plugin_release_runtime"));
    if (fn) {
        fn();
    }
}

}  // namespace

// 输出信息级日志到标准输出。
ThreadPool &PluginManager::Context::threadPool() {
    return defaultThreadPool();
}

void PluginManager::Context::logInfo(const std::string &message) {
    SIM_INFO(simlogger::LogCategory::Plugin) << message;
}

// 输出警告级日志到标准输出。
void PluginManager::Context::logWarn(const std::string &message) {
    SIM_WARN(simlogger::LogCategory::Plugin) << message;
}

// 输出错误级日志到标准错误。
void PluginManager::Context::logError(const std::string &message) {
    SIM_ERROR(simlogger::LogCategory::Plugin) << message;
}

// 按 id 查找已装载插件实例。
IPlugin *PluginManager::Context::findPlugin(const std::string &pluginId) {
    return owner_->findPlugin(pluginId);
}

// 插件侧看到的已装载 id 列表。
std::vector<std::string> PluginManager::Context::listLoadedPluginIds() const {
    return owner_->listLoadedPluginIds();
}

// 构造插件管理器并初始化上下文。
PluginManager::PluginManager()
    : ctx_(this), hostArgc_(0), hostArgv_(0) {}

// 析构时卸载全部已装载插件。
PluginManager::~PluginManager() {
    unloadAll();
}

// 设置宿主工作目录。
void PluginManager::setHostDirectory(const std::string &dir) {
    hostDir_ = dir;
}

// 设置宿主命令行参数。
void PluginManager::setHostArguments(int argc, char **argv) {
    hostArgc_ = argc;
    hostArgv_ = argv;
}

// 指定 plugins.json 的优先查找路径。
void PluginManager::setPluginConfigPath(const std::string &path) {
    pluginConfigPath_ = path;
}

// 返回字符串的小写副本。
std::string PluginManager::toLowerCopy(const std::string &s) {
    std::string out = s;
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
    }
    return out;
}

// 从路径中取出文件名部分。
std::string PluginManager::fileBaseName(const std::string &path) {
    const std::string::size_type pos = path.find_last_of("/\\");
    if (pos == std::string::npos) {
        return path;
    }
    return path.substr(pos + 1);
}

// 返回当前宿主期望的编译器标识。
std::string PluginManager::expectedCompiler() {
#if defined(__clang__)
    return "mingw-clang";
#elif defined(__GNUC__)
    return "gcc";
#elif defined(_MSC_VER)
    return "msvc";
#else
    return "unknown";
#endif
}

// 返回当前宿主期望的构建类型。
std::string PluginManager::expectedBuildType() {
#ifdef NDEBUG
    return "Release";
#else
    return "Debug";
#endif
}

// 比较语义化版本号，判断 have 是否不低于 need。
bool PluginManager::versionGreaterEqual(const std::string &have, const std::string &need) {
    // 简化：逐段比较数字
    std::vector<int> a, b;
    {
        std::stringstream ss(have);
        std::string part;
        while (std::getline(ss, part, '.')) {
            a.push_back(atoi(part.c_str()));
        }
    }
    {
        std::stringstream ss(need);
        std::string part;
        while (std::getline(ss, part, '.')) {
            b.push_back(atoi(part.c_str()));
        }
    }
    const std::size_t n = a.size() > b.size() ? a.size() : b.size();
    a.resize(n, 0);
    b.resize(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (a[i] > b[i]) return true;
        if (a[i] < b[i]) return false;
    }
    return true;
}

// 校验插件清单字段是否与宿主兼容。
Result PluginManager::validateManifest(const PluginManifest *m, const std::string &path,
                                       CheckReport *report) const {
    report->passed = true;
    report->items.clear();
    if (!m || !m->id || !m->version) {
        report->passed = false;
        report->summary = "manifest null/incomplete: " + path;
        return Result::error(Status::InvalidArgument, report->summary);
    }

    std::ostringstream abiExp;
    abiExp << kPluginAbiVersion;
    std::ostringstream abiAct;
    abiAct << m->abiVersion;
    addCheck(report, "abiVersion", abiExp.str(), abiAct.str(), m->abiVersion == kPluginAbiVersion);
    addCheck(report, "version", "非空", m->version, m->version[0] != '\0');

    const Result fileResult = checkPluginFile(path, report);

#if defined(_WIN32)
    const char *expOs = "windows";
#else
    const char *expOs = "linux";
#endif
    addCheck(report, "os", expOs, m->os ? m->os : "", m->os && std::string(m->os) == expOs);
    const char *expArch = hostArch();
    addCheck(report, "arch", expArch, m->arch ? m->arch : "",
             m->arch && std::string(m->arch) == expArch);

    const std::string expCompiler = expectedCompiler();
    addCheck(report, "compiler", expCompiler, m->compiler ? m->compiler : "",
             m->compiler && std::string(m->compiler) == expCompiler);

    // 构建类型：允许 Debug 插件在 Debug 宿主、Release 插件在 Release 宿主；
    // 也允许清单写 "Any"
    const std::string expBuild = expectedBuildType();
    const std::string actBuild = m->buildType ? m->buildType : "";
    const bool buildOk = (actBuild == "Any" || actBuild == expBuild);
    addCheck(report, "buildType", expBuild + " or Any", actBuild, buildOk);

    if (!report->passed) {
        report->summary = "插件校验失败: " + std::string(m->id);
        if (!fileResult.ok()) {
            return fileResult;
        }
        return Result::error(Status::VersionMismatch, report->summary);
    }
    report->summary = "ok: " + std::string(m->id);
    return Result::success();
}

// 打开插件 DLL 并校验清单，不创建实例。
Result PluginManager::checkPlugin(const std::string &path, CheckReport *outReport) {
    CheckReport local;
    CheckReport *report = outReport ? outReport : &local;

    DynamicLibrary lib;
    Result r = lib.open(path);
    if (!r.ok()) {
        report->passed = false;
        report->summary = r.message;
        return r;
    }
    SimfwManifestFn manifestFn =
        reinterpret_cast<SimfwManifestFn>(lib.symbol("simfw_plugin_manifest"));
    if (!manifestFn) {
        report->passed = false;
        report->summary = "missing export simfw_plugin_manifest";
        return Result::error(Status::Failed, report->summary);
    }
    return validateManifest(manifestFn(), path, report);
}

// 扫描目录，收集插件动态库文件路径。
Result PluginManager::discoverDirectory(const std::string &dir, std::vector<std::string> *outPaths) {
    if (!outPaths) {
        return Result::error(Status::InvalidArgument, "null outPaths");
    }
    outPaths->clear();
#if defined(_WIN32)
    const std::string pattern = dir + "\\*.dll";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return Result::success();
    }
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            outPaths->push_back(dir + "\\" + fd.cFileName);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir.c_str());
    if (!d) {
        return Result::success();
    }
    while (dirent *ent = readdir(d)) {
        const std::string name = ent->d_name;
        if (endsWith(name, ".so")) {
            outPaths->push_back(dir + "/" + name);
        }
    }
    closedir(d);
#endif
    std::sort(outPaths->begin(), outPaths->end());
    return Result::success();
}

/**
 * @brief 决定启动顺序。
 * - preferredOrder 为空：Kahn 依赖拓扑
 * - preferredOrder 非空：必须覆盖当前已装载集合，且依赖出现在前面
 */
Result PluginManager::resolveLoadOrder(std::vector<std::string> *orderedIds,
                                       const std::vector<std::string> *preferredOrder) const {
    if (!orderedIds) {
        return Result::error(Status::InvalidArgument, "null orderedIds");
    }

    if (preferredOrder && !preferredOrder->empty()) {
        if (preferredOrder->size() != plugins_.size()) {
            return Result::error(Status::InvalidArgument,
                                 "config order size mismatch with loaded plugins");
        }
        std::map<std::string, std::size_t> pos;
        for (std::size_t i = 0; i < preferredOrder->size(); ++i) {
            const std::string &id = (*preferredOrder)[i];
            if (plugins_.find(id) == plugins_.end()) {
                return Result::error(Status::NotFound,
                                     "config order references unknown plugin: " + id);
            }
            if (pos.find(id) != pos.end()) {
                return Result::error(Status::AlreadyExists,
                                     "duplicate plugin in config order: " + id);
            }
            pos[id] = i;
        }
        for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it =
                 plugins_.begin();
             it != plugins_.end(); ++it) {
            if (pos.find(it->first) == pos.end()) {
                return Result::error(Status::InvalidArgument,
                                     "loaded plugin missing from config order: " + it->first);
            }
            const LoadedPlugin &lp = *it->second;
            for (std::size_t d = 0; d < lp.deps.size(); ++d) {
                const PluginDependency &dep = lp.deps[d];
                if (dep.optional) {
                    continue;
                }
                if (plugins_.find(dep.id) == plugins_.end()) {
                    return Result::error(Status::DependencyMissing,
                                         "missing dependency " + dep.id + " for " + lp.id);
                }
                const LoadedPlugin &depLp = *plugins_.find(dep.id)->second;
                if (!versionGreaterEqual(depLp.version, dep.minVersion)) {
                    return Result::error(Status::VersionMismatch,
                                         "dependency version too low: " + dep.id + " for " + lp.id);
                }
                if (pos[dep.id] >= pos[lp.id]) {
                    return Result::error(
                        Status::InvalidArgument,
                        "plugins.json 顺序错误: 必须先装依赖 \"" + dep.id +
                            "\"，再装 \"" + lp.id + "\"");
                }
            }
        }
        *orderedIds = *preferredOrder;
        return Result::success();
    }

    // Kahn 拓扑；检测环
    std::map<std::string, int> indeg;
    std::map<std::string, std::vector<std::string> > adj;
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.begin();
         it != plugins_.end(); ++it) {
        indeg[it->first] = 0;
    }
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.begin();
         it != plugins_.end(); ++it) {
        const LoadedPlugin &lp = *it->second;
        for (std::size_t i = 0; i < lp.deps.size(); ++i) {
            const PluginDependency &dep = lp.deps[i];
            if (plugins_.find(dep.id) == plugins_.end()) {
                if (!dep.optional) {
                    return Result::error(Status::DependencyMissing,
                                         "missing dependency " + dep.id + " for " + lp.id);
                }
                continue;
            }
            const LoadedPlugin &depLp = *plugins_.find(dep.id)->second;
            if (!versionGreaterEqual(depLp.version, dep.minVersion)) {
                return Result::error(Status::VersionMismatch,
                                     "dependency version too low: " + dep.id + " for " + lp.id);
            }
            adj[dep.id].push_back(lp.id);
            indeg[lp.id] += 1;
        }
    }

    std::queue<std::string> q;
    for (std::map<std::string, int>::const_iterator it = indeg.begin(); it != indeg.end(); ++it) {
        if (it->second == 0) {
            q.push(it->first);
        }
    }
    orderedIds->clear();
    while (!q.empty()) {
        const std::string u = q.front();
        q.pop();
        orderedIds->push_back(u);
        const std::vector<std::string> &next = adj[u];
        for (std::size_t i = 0; i < next.size(); ++i) {
            const std::string &v = next[i];
            indeg[v] -= 1;
            if (indeg[v] == 0) {
                q.push(v);
            }
        }
    }
    if (orderedIds->size() != plugins_.size()) {
        std::string msg = "cyclic plugin dependency detected";
        bool any = false;
        for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it =
                 plugins_.begin();
             it != plugins_.end(); ++it) {
            bool listed = false;
            for (std::size_t i = 0; i < orderedIds->size(); ++i) {
                if ((*orderedIds)[i] == it->first) {
                    listed = true;
                    break;
                }
            }
            if (listed) {
                continue;
            }
            msg += any ? ", " : ": ";
            msg += it->first;
            any = true;
        }
        return Result::error(Status::CyclicDependency, msg);
    }
    return Result::success();
}

/**
 * @brief 打开动态库并读清单。不创建实例，这样可以先排依赖再 onInit。
 */
std::string PluginManager::normalizePath(const std::string &path) {
    std::string out = path;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\\') {
            out[i] = '/';
        }
#if defined(_WIN32)
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
#endif
    }
    return out;
}

void PluginManager::releaseRetained() {
    std::lock_guard<std::mutex> lock(pluginsMu_);
    for (std::map<std::string, RetainedModule>::iterator it = retainedByPath_.begin();
         it != retainedByPath_.end(); ++it) {
        if (!it->second.lib) {
            continue;
        }
        callReleaseRuntime(it->second.lib.get());
        it->second.lib->detach();
        it->second.lib.reset();
    }
    retainedByPath_.clear();
}

Result PluginManager::openPlugin(LoadedPlugin &lp) {
    const std::string key = normalizePath(lp.path);
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        std::map<std::string, RetainedModule>::iterator parked = retainedByPath_.find(key);
        if (parked != retainedByPath_.end()) {
            lp.lib = std::move(parked->second.lib);
            lp.createFn = parked->second.createFn;
            lp.destroyFn = parked->second.destroyFn;
            lp.keepMapped = true;
            retainedByPath_.erase(parked);
        }
    }
    if (!lp.lib) {
        Result header = checkPluginFile(lp.path, &lp.lastReport);
        if (!header.ok()) {
            lp.state = PluginState::Faulted;
            return header;
        }
        lp.lib.reset(new DynamicLibrary());
        Result opened = lp.lib->open(lp.path);
        if (!opened.ok()) {
            lp.state = PluginState::Faulted;
            return opened;
        }
    }
    SimfwManifestFn manifestFn =
        reinterpret_cast<SimfwManifestFn>(lp.lib->symbol("simfw_plugin_manifest"));
    if (!lp.createFn) {
        lp.createFn = reinterpret_cast<SimfwCreateFn>(lp.lib->symbol("simfw_create_plugin"));
    }
    if (!lp.destroyFn) {
        lp.destroyFn = reinterpret_cast<SimfwDestroyFn>(lp.lib->symbol("simfw_destroy_plugin"));
    }
    KeepMappedFn keepFn = reinterpret_cast<KeepMappedFn>(lp.lib->symbol("simfw_plugin_keep_mapped"));
    if (keepFn && keepFn() != 0) {
        lp.keepMapped = true;
    }
    SimfwCreateFn createFn = lp.createFn;
    if (!manifestFn || !createFn || !lp.destroyFn) {
        lp.state = PluginState::Faulted;
        return Result::error(Status::Failed, "plugin missing required exports: " + lp.path);
    }
    const PluginManifest *m = manifestFn();
    Result r = validateManifest(m, lp.path, &lp.lastReport);
    if (!r.ok()) {
        lp.state = PluginState::Faulted;
        return r;
    }
    lp.id = m->id;
    lp.name = m->name ? m->name : m->id;
    lp.version = m->version;
    lp.compiler = m->compiler ? m->compiler : "";
    lp.buildType = m->buildType ? m->buildType : "";
    lp.deps.clear();
    if (m->dependencies && m->dependencyCount) {
        for (std::size_t i = 0; i < m->dependencyCount; ++i) {
            lp.deps.push_back(m->dependencies[i]);
        }
    }
    lp.state = PluginState::Checked;
    ctx_.logInfo(std::string("插件校验通过: ") + lp.id + " " + lp.version + " " +
                 lp.compiler + " " + lp.buildType);
    return Result::success();
}

Result PluginManager::activatePlugin(LoadedPlugin &lp) {
    if (!lp.createFn) {
        lp.state = PluginState::Faulted;
        return Result::error(Status::Failed, "plugin is not open: " + lp.path);
    }
    if (lp.instance) {
        return Result::success();
    }
    PluginActivation running(lp.id);
    lp.instance = lp.createFn();
    if (!lp.instance) {
        lp.state = PluginState::Faulted;
        return Result::error(Status::Failed, "create_plugin returned null");
    }
    lp.state = PluginState::Loaded;
    Result r = lp.instance->onLoad(ctx_);
    if (!r.ok()) {
        lp.state = PluginState::Faulted;
        return r;
    }
    r = lp.instance->onInit();
    if (!r.ok()) {
        lp.state = PluginState::Faulted;
        return r;
    }
    lp.state = PluginState::Initialized;
    return Result::success();
}

Result PluginManager::loadOneUnlocked(LoadedPlugin &lp) {
    Result r = openPlugin(lp);
    if (!r.ok()) {
        return r;
    }
    return activatePlugin(lp);
}

// 调用插件 onStart 并标记为 Running。
Result PluginManager::startOne(LoadedPlugin &lp) {
    if (!lp.instance) {
        return Result::error(Status::BadState, "null plugin instance");
    }
    Result r;
    PluginActivation running(lp.id);
    try {
        r = lp.instance->onStart();
    } catch (const std::exception &ex) {
        lp.state = PluginState::Faulted;
        return Result::error(Status::Failed,
                             std::string("onStart 异常: ") + ex.what());
    }
    if (!r.ok()) {
        lp.state = PluginState::Faulted;
        return r;
    }
    lp.state = PluginState::Running;
    return Result::success();
}

/**
 * @brief 卸载单个插件。
 * 普通插件 FreeLibrary。仿真引擎只销毁实例，动态库留着，同一个进程可以再创建实例。
 * 进程退出时对仿真引擎调用 simfw_plugin_release_runtime，然后 detach，仍然不 FreeLibrary。
 */
Result PluginManager::stopUnloadOne(LoadedPlugin &lp, bool processExit) {
    const int subsBefore = bus_.subscriptionCount();
    const std::size_t queued = defaultThreadPool().queuedTasks();
    if (lp.instance && !lp.stopInvoked &&
        (lp.state == PluginState::Running || lp.state == PluginState::Initialized ||
         lp.state == PluginState::Faulted)) {
        PluginActivation stopping(lp.id);
        if (lp.state == PluginState::Running) {
            lp.instance->onStop();
        }
        lp.stopInvoked = true;
        lp.state = PluginState::Stopped;
    }
    // waitIdle 会把后台派发暂停。无论后面成功与否，都要恢复，否则其它插件收不到事件。
    struct ResumeDispatch {
        EventBus &bus;
        explicit ResumeDispatch(EventBus &b) : bus(b) {}
        ~ResumeDispatch() { bus.resumeDispatch(); }
    } resume(bus_);
    if (!bus_.waitIdleFor(3000)) {
        return Result::error(Status::Timeout,
                             "尚不具备安全卸载条件：总线上的回调还没结束");
    }
    bus_.flush();
    if (!lp.id.empty()) {
        bus_.unsubscribePlugin(lp.id);
    }
    defaultThreadPool().dropQueuedFor(lp.id);
    if (!defaultThreadPool().waitOwnerIdle(lp.id, 3000)) {
        return Result::error(Status::Timeout,
                             "尚不具备安全卸载条件：线程池任务还在执行");
    }
    if (lp.instance) {
        PluginActivation unloading(lp.id);
        lp.instance->onUnload();
        if (lp.destroyFn) {
            lp.destroyFn(lp.instance);
        }
        lp.instance = 0;
    }
    std::string libraryNote = "动态库已释放";
    if (lp.lib) {
        if (lp.keepMapped && !processExit) {
            RetainedModule kept;
            kept.path = lp.path;
            kept.id = lp.id;
            kept.createFn = lp.createFn;
            kept.destroyFn = lp.destroyFn;
            kept.lib = std::move(lp.lib);
            {
                std::lock_guard<std::mutex> lock(pluginsMu_);
                retainedByPath_[normalizePath(kept.path)] = std::move(kept);
            }
            libraryNote = "动态库保持映射，可再装载";
        } else if (lp.keepMapped) {
            callReleaseRuntime(lp.lib.get());
            lp.lib->detach();
            lp.lib.reset();
            libraryNote = "进程退出，动态库保持映射";
        } else {
            lp.lib->close();
            lp.lib.reset();
        }
    }
    lp.state = PluginState::Stopped;
    const int subsAfter = bus_.subscriptionCount();
    std::ostringstream diag;
    diag << "状态诊断 " << (lp.id.empty() ? lp.path : lp.id)
         << "：卸载前订阅 " << subsBefore
         << "，卸载后订阅 " << subsAfter
         << "，排队任务 " << queued
         << "，事件已排空，" << libraryNote;
    ctx_.logInfo(diag.str());
    if (subsAfter > subsBefore) {
        ctx_.logWarn("状态诊断 " + lp.id + "：卸载后订阅变多，可能有残留");
    }
    return Result::success();
}

// 装载并启动单个插件文件。失败时把原因写入日志，调用方仍拿到原来的 Result。
Result PluginManager::loadPlugin(const std::string &path) {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::LoadPlugin)) {
        return Result::error(Status::PermissionDenied, "permission denied");
    }
    std::unique_ptr<LoadedPlugin> lp(new LoadedPlugin());
    lp->path = path;
    Result r = loadOneUnlocked(*lp);
    if (!r.ok()) {
        ctx_.logError("load failed: " + path + " : " + r.message);
        stopUnloadOne(*lp, false);
        return r;
    }
    std::string problem;
    Status problemStatus = Status::Ok;
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        if (plugins_.find(lp->id) != plugins_.end()) {
            problem = "duplicate plugin id: " + lp->id;
            problemStatus = Status::AlreadyExists;
        } else {
            for (std::size_t i = 0; i < lp->deps.size(); ++i) {
                const PluginDependency &dep = lp->deps[i];
                std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator depIt =
                    plugins_.find(dep.id);
                if (depIt == plugins_.end()) {
                    if (!dep.optional) {
                        problem = "missing dependency " + dep.id;
                        problemStatus = Status::DependencyMissing;
                        break;
                    }
                    continue;
                }
                if (!versionGreaterEqual(depIt->second->version, dep.minVersion)) {
                    problem = "dependency version too low: " + dep.id + " for " + lp->id;
                    problemStatus = Status::VersionMismatch;
                    break;
                }
            }
        }
    }
    if (problemStatus != Status::Ok) {
        ctx_.logError("load failed: " + path + " : " + problem);
        stopUnloadOne(*lp, false);
        return Result::error(problemStatus, problem);
    }
    r = startOne(*lp);
    if (!r.ok()) {
        ctx_.logError("load failed: " + path + " : " + r.message);
        stopUnloadOne(*lp, false);
        return r;
    }
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        loadOrder_.push_back(lp->id);
        plugins_[lp->id] = std::move(lp);
    }
    return Result::success();
}

/**
 * @brief 装载整个插件目录（宿主最常用）。
 * 自动查找 plugins.json；有清单则按清单筛序，否则全量 + 依赖序。
 */
Result PluginManager::loadDirectory(const std::string &dir) {
    PluginLoadConfig cfg;
    Result r = findDefaultPluginConfig(dir, &cfg);
    if (!r.ok() && r.status != Status::NotFound) {
        return r;
    }
    // NotFound：保持 cfg 为空 → 全量装载
    if (r.status == Status::NotFound) {
        cfg.entries.clear();
        cfg.sourcePath.clear();
    }
    return loadDirectory(dir, cfg);
}

// 按约定候选路径查找并解析默认 plugins.json。
Result PluginManager::findDefaultPluginConfig(const std::string &pluginsDir,
                                              PluginLoadConfig *out) const {
    if (!out) {
        return Result::error(Status::InvalidArgument, "null config out");
    }
    out->entries.clear();
    out->sourcePath.clear();

    std::vector<std::string> candidates;
    if (!pluginConfigPath_.empty()) {
        candidates.push_back(pluginConfigPath_);
    }
    // 固定约定：宿主旁 config/plugins.json（仓库源文件在 config/）
    if (!hostDir_.empty()) {
        candidates.push_back(hostDir_ + "/config/plugins.json");
        candidates.push_back(hostDir_ + "\\config\\plugins.json");
    }
    // 兼容旧布局
    candidates.push_back(pluginsDir + "/plugins.json");
    candidates.push_back(pluginsDir + "\\plugins.json");
    if (!hostDir_.empty()) {
        candidates.push_back(hostDir_ + "/plugins.json");
        candidates.push_back(hostDir_ + "\\plugins.json");
    }

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        std::ifstream probe(candidates[i].c_str());
        if (!probe) {
            continue;
        }
        probe.close();
        return loadPluginLoadConfigFile(candidates[i], out);
    }
    return Result::error(Status::NotFound, "plugins.json not found");
}

/**
 * @brief 把配置条目（插件 id 或 DLL 名）映射到已装载插件的 id。
 * 必须在 loadOneUnlocked 之后调用，避免为读清单而二次 LoadLibrary（OMNeT 会报错）。
 */
std::string PluginManager::matchConfiguredEntry(const std::string &entry) const {
    if (plugins_.find(entry) != plugins_.end()) {
        return entry;
    }
    const std::string key = toLowerCopy(entry);
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it =
             plugins_.begin();
         it != plugins_.end(); ++it) {
        const std::string base = fileBaseName(it->second->path);
        std::string stem = base;
        const std::string::size_type dot = stem.find_last_of('.');
        if (dot != std::string::npos) {
            stem = stem.substr(0, dot);
        }
        if (toLowerCopy(base) == key || toLowerCopy(stem) == key) {
            return it->first;
        }
    }
    return std::string();
}

void PluginManager::rollbackIds(const std::vector<std::string> &ids) {
    for (std::size_t k = ids.size(); k > 0; --k) {
        std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(ids[k - 1]);
        if (it == plugins_.end()) {
            continue;
        }
        stopUnloadOne(*it->second, false);
        plugins_.erase(it);
    }
}

// 只打开动态库并读清单。onInit 要等依赖顺序出来再做。
Result PluginManager::preparePaths(const std::vector<std::string> &paths,
                                   std::vector<std::string> *prepared) {
    if (!prepared) {
        return Result::error(Status::InvalidArgument, "null prepared");
    }
    prepared->clear();
    for (std::size_t i = 0; i < paths.size(); ++i) {
        std::unique_ptr<LoadedPlugin> lp(new LoadedPlugin());
        lp->path = paths[i];
        Result r = openPlugin(*lp);
        if (!r.ok()) {
            ctx_.logError("load failed: " + paths[i] + " : " + r.message);
            ctx_.logInfo("动态装载：装载失败，逆序回滚");
            stopUnloadOne(*lp, false);
            rollbackIds(*prepared);
            prepared->clear();
            return r;
        }
        if (plugins_.find(lp->id) != plugins_.end()) {
            const std::string msg = "duplicate plugin id: " + lp->id;
            ctx_.logInfo("动态装载：重复插件，逆序回滚");
            stopUnloadOne(*lp, false);
            rollbackIds(*prepared);
            prepared->clear();
            return Result::error(Status::AlreadyExists, msg);
        }
        prepared->push_back(lp->id);
        plugins_[lp->id] = std::move(lp);
    }
    return Result::success();
}

Result PluginManager::activateInOrder(const std::vector<std::string> &order,
                                      const std::vector<std::string> &prepared) {
    for (std::size_t i = 0; i < order.size(); ++i) {
        std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(order[i]);
        if (it == plugins_.end() || !it->second) {
            const Result missing =
                Result::error(Status::NotFound, "plugin missing before init: " + order[i]);
            ctx_.logError("load failed: " + order[i] + " : " + missing.message);
            rollbackIds(order);
            rollbackIds(prepared);
            return missing;
        }
        LoadedPlugin &lp = *it->second;
        if (lp.instance) {
            continue;
        }
        const Result r = activatePlugin(lp);
        if (!r.ok()) {
            ctx_.logError("load failed: " + lp.path + " : " + r.message);
            ctx_.logInfo("动态装载：装载失败，逆序回滚");
            rollbackIds(order);       // 依赖顺序的逆序：先卸依赖方
            rollbackIds(prepared);    // 还没进启动顺序的，关掉动态库
            return r;
        }
    }
    return Result::success();
}

// 按给定顺序依次启动插件，失败则回滚。
Result PluginManager::startInOrder(const std::vector<std::string> &order) {
    {
        std::ostringstream oss;
        oss << "依赖解析：按序启动";
        for (std::size_t i = 0; i < order.size(); ++i) {
            oss << " " << order[i] << "@" << plugins_[order[i]]->version;
        }
        ctx_.logInfo(oss.str());
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        LoadedPlugin &lp = *plugins_[order[i]];
        Result r = startOne(lp);
        if (!r.ok()) {
            ctx_.logError("start failed: " + order[i] + " : " + r.message);
            ctx_.logInfo("动态装载：启动失败，逆序回滚");
            for (std::size_t n = order.size(); n > 0; --n) {
                stopUnloadOne(*plugins_[order[n - 1]], false);
            }
            plugins_.clear();
            loadOrder_.clear();
            return r;
        }
        loadOrder_.push_back(order[i]);
        ctx_.logInfo(std::string("plugin running: ") + order[i] + " v" + lp.version);
    }
    return Result::success();
}

// 装载路径列表后解析顺序并启动。
Result PluginManager::loadPathsAndStart(const std::vector<std::string> &paths,
                                        const std::vector<std::string> *preferredOrder) {
    std::vector<std::string> prepared;
    Result r = preparePaths(paths, &prepared);
    if (!r.ok()) {
        return r;
    }
    std::vector<std::string> order;
    r = resolveLoadOrder(&order, preferredOrder);
    if (!r.ok()) {
        rollbackIds(prepared);
        return r;
    }
    r = activateInOrder(order, prepared);
    if (!r.ok()) {
        return r;
    }
    return startInOrder(order);
}

// 按装载清单筛选并启动目录内插件。
Result PluginManager::loadDirectory(const std::string &dir, const PluginLoadConfig &config) {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::LoadPlugin)) {
        return Result::error(Status::PermissionDenied, "permission denied");
    }
    std::vector<std::string> discovered;
    Result r = discoverDirectory(dir, &discovered);
    if (!r.ok()) {
        return r;
    }
    if (discovered.empty()) {
        ctx_.logWarn("no plugins found in " + dir);
        return Result::success();
    }

    if (!config.hasEntries()) {
        ctx_.logInfo(
            "未使用 plugins.json（或清单为空）：装载目录内全部插件，顺序按依赖自动排序");
        return loadPathsAndStart(discovered, 0);
    }

    ctx_.logInfo("使用插件装载清单: " + config.sourcePath);
    for (std::size_t i = 0; i < config.entries.size(); ++i) {
        std::ostringstream oss;
        oss << "  [" << (i + 1) << "] " << config.entries[i];
        ctx_.logInfo(oss.str());
    }

    // 每个 DLL 只 LoadLibrary 一次：先读清单，再按清单留下要装的，然后按依赖顺序初始化。
    std::vector<std::string> prepared;
    r = preparePaths(discovered, &prepared);
    if (!r.ok()) {
        return r;
    }

    std::vector<std::string> preferred;
    for (std::size_t i = 0; i < config.entries.size(); ++i) {
        const std::string id = matchConfiguredEntry(config.entries[i]);
        if (id.empty()) {
            rollbackIds(prepared);
            return Result::error(Status::NotFound,
                                 "plugins.json 找不到插件: " + config.entries[i]);
        }
        for (std::size_t k = 0; k < preferred.size(); ++k) {
            if (preferred[k] == id) {
                rollbackIds(prepared);
                return Result::error(Status::AlreadyExists,
                                     "plugins.json 重复指定插件: " + id);
            }
        }
        preferred.push_back(id);
    }

    // 卸掉未出现在清单中的插件
    std::vector<std::string> loaded;
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.begin();
         it != plugins_.end(); ++it) {
        loaded.push_back(it->first);
    }
    for (std::size_t i = 0; i < loaded.size(); ++i) {
        bool keep = false;
        for (std::size_t k = 0; k < preferred.size(); ++k) {
            if (preferred[k] == loaded[i]) {
                keep = true;
                break;
            }
        }
        if (!keep) {
            ctx_.logInfo("按清单跳过插件: " + loaded[i]);
            stopUnloadOne(*plugins_[loaded[i]], false);
            plugins_.erase(loaded[i]);
        }
    }

    std::vector<std::string> order;
    r = resolveLoadOrder(&order, &preferred);
    if (!r.ok()) {
        rollbackIds(prepared);
        return r;
    }
    r = activateInOrder(order, prepared);
    if (!r.ok()) {
        return r;
    }
    return startInOrder(order);
}

// 卸载指定 id 的插件（仍被依赖时拒绝）。
Result PluginManager::unloadPlugin(const std::string &pluginId) {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::LoadPlugin)) {
        return Result::error(Status::PermissionDenied, "permission denied");
    }
    std::unique_ptr<LoadedPlugin> taken;
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(pluginId);
        if (it == plugins_.end()) {
            return Result::error(Status::NotFound, "plugin not found: " + pluginId);
        }
        for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator jt = plugins_.begin();
             jt != plugins_.end(); ++jt) {
            if (jt->first == pluginId) {
                continue;
            }
            for (std::size_t i = 0; i < jt->second->deps.size(); ++i) {
                if (!jt->second->deps[i].optional && jt->second->deps[i].id == pluginId) {
                    return Result::error(Status::Busy, "plugin still required by " + jt->first);
                }
            }
        }
        taken = std::move(it->second);
        plugins_.erase(it);
        loadOrder_.erase(std::remove(loadOrder_.begin(), loadOrder_.end(), pluginId),
                         loadOrder_.end());
    }
    Result r = stopUnloadOne(*taken, false);
    if (!r.ok()) {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        plugins_[pluginId] = std::move(taken);
        loadOrder_.push_back(pluginId);
        return r;
    }
    return Result::success();
}

// 按相反启动顺序卸载全部插件。进程退出路径：保留型库做最后一次释放。
Result PluginManager::unloadAll() {
    std::vector<std::string> order;
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        order = loadOrder_;
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::string id = order[order.size() - 1 - i];
        std::unique_ptr<LoadedPlugin> taken;
        {
            std::lock_guard<std::mutex> lock(pluginsMu_);
            std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(id);
            if (it == plugins_.end()) {
                continue;
            }
            taken = std::move(it->second);
            plugins_.erase(it);
        }
        if (taken) {
            stopUnloadOne(*taken, true);
        }
    }
    std::vector<std::string> rest;
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.begin();
             it != plugins_.end(); ++it) {
            rest.push_back(it->first);
        }
    }
    for (std::size_t i = 0; i < rest.size(); ++i) {
        std::unique_ptr<LoadedPlugin> taken;
        {
            std::lock_guard<std::mutex> lock(pluginsMu_);
            std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(rest[i]);
            if (it == plugins_.end()) {
                continue;
            }
            taken = std::move(it->second);
            plugins_.erase(it);
        }
        if (taken) {
            stopUnloadOne(*taken, true);
        }
    }
    {
        std::lock_guard<std::mutex> lock(pluginsMu_);
        loadOrder_.clear();
    }
    releaseRetained();
    return Result::success();
}

// 返回已启动插件 id 列表（按启动顺序）。
std::vector<std::string> PluginManager::listPluginIds() const {
    std::lock_guard<std::mutex> lock(pluginsMu_);
    return loadOrder_;
}

// 已装载进 map 的插件。std::map 按 id 排序，所以结果是字典序。
std::vector<std::string> PluginManager::listLoadedPluginIds() const {
    std::lock_guard<std::mutex> lock(pluginsMu_);
    std::vector<std::string> ids;
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.begin();
         it != plugins_.end(); ++it) {
        ids.push_back(it->first);
    }
    return ids;
}

// 查询指定插件的生命周期状态。
PluginState PluginManager::pluginState(const std::string &pluginId) const {
    std::lock_guard<std::mutex> lock(pluginsMu_);
    std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.find(pluginId);
    if (it == plugins_.end()) {
        return PluginState::Discovered;
    }
    return it->second->state;
}

// 按 id 查找已装载插件实例指针。
IPlugin *PluginManager::findPlugin(const std::string &pluginId) const {
    std::lock_guard<std::mutex> lock(pluginsMu_);
    std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.find(pluginId);
    if (it == plugins_.end() || !it->second) {
        return 0;
    }
    return it->second->instance;
}

bool PluginManager::pluginInfo(const std::string &pluginId, PluginInfo *out) const {
    if (!out) {
        return false;
    }
    std::lock_guard<std::mutex> lock(pluginsMu_);
    std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.find(pluginId);
    if (it == plugins_.end() || !it->second) {
        return false;
    }
    const LoadedPlugin &lp = *it->second;
    out->id = lp.id;
    out->name = lp.name;
    out->version = lp.version;
    out->state = lp.state;
    out->dependencies = lp.deps;
    return true;
}

void PluginManager::enqueueLoad(std::uint64_t requestId, const std::string &path) {
    std::lock_guard<std::mutex> lock(hotplugMu_);
    HotplugJob job;
    job.requestId = requestId;
    job.unload = false;
    job.argument = path;
    hotplugJobs_.push_back(job);
}

void PluginManager::enqueueUnload(std::uint64_t requestId, const std::string &pluginId) {
    std::lock_guard<std::mutex> lock(hotplugMu_);
    HotplugJob job;
    job.requestId = requestId;
    job.unload = true;
    job.argument = pluginId;
    hotplugJobs_.push_back(job);
}

int PluginManager::drainHotplug() {
    std::vector<HotplugJob> jobs;
    {
        std::lock_guard<std::mutex> lock(hotplugMu_);
        jobs.swap(hotplugJobs_);
    }
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        const HotplugJob &job = jobs[i];
        Result r = job.unload ? unloadPlugin(job.argument) : loadPlugin(job.argument);
        simapi::PluginOpResultEvent ev;
        ev.requestId = job.requestId;
        ev.action = job.unload ? "unload" : "load";
        ev.ok = r.ok();
        ev.status = static_cast<int>(r.status);
        if (r.ok()) {
            ev.message = job.unload ? ("已卸载 " + job.argument) : ("已装载 " + job.argument);
        } else {
            ev.message = r.message;
        }
        ev.summary = ev.message;
        bus_.publish(ev);
    }
    return static_cast<int>(jobs.size());
}

}  // namespace simfw
