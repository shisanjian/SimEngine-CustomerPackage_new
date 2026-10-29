/**
 * @file PluginManager.cpp
 * @brief 插件管理器实现（给 C++ 新手）
 *
 * 装载目录的大流程：
 *   1. discoverDirectory   找出所有 .dll
 *   2. 对每个 dll：LoadLibrary → 读清单 → create → onLoad → onInit
 *   3. resolveLoadOrder    按依赖做拓扑排序（有环就报错）
 *   4. 按顺序 onStart
 *   若中途失败：已经 start 的按相反顺序 stop/unload
 *
 * 卸载时故意不 FreeLibrary（见 stopUnloadOne），避免 OMNeT 插件崩。
 */

#include "simfw/PluginManager.h"
#include "simauth/AuthService.h"
#include "simlogger/SimLogger.h"

#include <algorithm>
#include <cctype>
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

#if defined(_WIN32)
    const char *expOs = "windows";
#else
    const char *expOs = "linux";
#endif
    addCheck(report, "os", expOs, m->os ? m->os : "", m->os && std::string(m->os) == expOs);
    addCheck(report, "arch", "x86_64", m->arch ? m->arch : "",
             m->arch && std::string(m->arch) == "x86_64");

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
        report->summary = "plugin check failed: " + std::string(m->id);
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
                                     "dependency version too low: " + dep.id);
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
        return Result::error(Status::CyclicDependency, "cyclic plugin dependency detected");
    }
    return Result::success();
}

/**
 * @brief 装载并初始化一个插件（尚未 onStart）。
 * 步骤：打开 DLL → 取导出函数 → 校验清单 → create → onLoad → onInit
 */
Result PluginManager::loadOneUnlocked(LoadedPlugin &lp) {
    lp.lib.reset(new DynamicLibrary());
    Result r = lp.lib->open(lp.path);
    if (!r.ok()) {
        lp.state = PluginState::Faulted;
        return r;
    }
    SimfwManifestFn manifestFn =
        reinterpret_cast<SimfwManifestFn>(lp.lib->symbol("simfw_plugin_manifest"));
    SimfwCreateFn createFn = reinterpret_cast<SimfwCreateFn>(lp.lib->symbol("simfw_create_plugin"));
    lp.destroyFn = reinterpret_cast<SimfwDestroyFn>(lp.lib->symbol("simfw_destroy_plugin"));
    if (!manifestFn || !createFn || !lp.destroyFn) {
        lp.state = PluginState::Faulted;
        return Result::error(Status::Failed, "plugin missing required exports: " + lp.path);
    }
    const PluginManifest *m = manifestFn();
    r = validateManifest(m, lp.path, &lp.lastReport);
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
    lp.instance = createFn();
    if (!lp.instance) {
        lp.state = PluginState::Faulted;
        return Result::error(Status::Failed, "create_plugin returned null");
    }
    lp.state = PluginState::Loaded;
    r = lp.instance->onLoad(ctx_);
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

// 调用插件 onStart 并标记为 Running。
Result PluginManager::startOne(LoadedPlugin &lp) {
    if (!lp.instance) {
        return Result::error(Status::BadState, "null plugin instance");
    }
    Result r;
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
 * 注意：对动态库调用 detach 而不是 FreeLibrary，
 * 避免 OMNeT 等复杂运行时在卸载时因静态析构崩溃。
 */
Result PluginManager::stopUnloadOne(LoadedPlugin &lp) {
    if (lp.instance) {
        if (lp.state == PluginState::Running) {
            lp.instance->onStop();
            lp.state = PluginState::Stopped;
        }
        // waitIdle 会把后台派发暂停。无论 onUnload 是否成功，都要恢复，否则后面的插件收不到事件。
        struct ResumeDispatch {
            EventBus &bus;
            explicit ResumeDispatch(EventBus &b) : bus(b) {}
            ~ResumeDispatch() { bus.resumeDispatch(); }
        } resume(bus_);
        // 总线回调里拿着插件对象。等这条回调返回，再在本线程把剩余事件处理完，然后才能 delete。
        bus_.waitIdle();
        bus_.flush();
        lp.instance->onUnload();
        if (lp.destroyFn) {
            lp.destroyFn(lp.instance);
        }
        lp.instance = 0;
    }
    // 含 OMNeT 等复杂运行时的模块在 FreeLibrary 时极易因静态析构崩溃；
    // 放弃句柄所有权，进程退出时由 OS 回收。
    if (lp.lib) {
        lp.lib->detach();
        lp.lib.reset();
    }
    lp.state = PluginState::Stopped;
    return Result::success();
}

// 装载并启动单个插件文件。
Result PluginManager::loadPlugin(const std::string &path) {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::LoadPlugin)) {
        return Result::error(Status::PermissionDenied, "permission denied");
    }
    std::unique_ptr<LoadedPlugin> lp(new LoadedPlugin());
    lp->path = path;
    Result r = loadOneUnlocked(*lp);
    if (!r.ok()) {
        stopUnloadOne(*lp);
        return r;
    }
    // 临时放入 map 做依赖解析时，单插件装载：依赖必须已在 map
    for (std::size_t i = 0; i < lp->deps.size(); ++i) {
        if (!lp->deps[i].optional && plugins_.find(lp->deps[i].id) == plugins_.end()) {
            const std::string msg = "missing dependency " + lp->deps[i].id;
            stopUnloadOne(*lp);
            return Result::error(Status::DependencyMissing, msg);
        }
    }
    r = startOne(*lp);
    if (!r.ok()) {
        stopUnloadOne(*lp);
        return r;
    }
    loadOrder_.push_back(lp->id);
    plugins_[lp->id] = std::move(lp);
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

// 仅装载并初始化给定路径列表，不调用 onStart。
Result PluginManager::loadPathsOnly(const std::vector<std::string> &paths) {
    std::vector<std::string> loadedIds;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        std::unique_ptr<LoadedPlugin> lp(new LoadedPlugin());
        lp->path = paths[i];
        Result r = loadOneUnlocked(*lp);
        if (!r.ok()) {
            ctx_.logError("load failed: " + paths[i] + " : " + r.message);
            stopUnloadOne(*lp);
            for (std::size_t k = 0; k < loadedIds.size(); ++k) {
                const std::string id = loadedIds[loadedIds.size() - 1 - k];
                stopUnloadOne(*plugins_[id]);
                plugins_.erase(id);
            }
            return r;
        }
        if (plugins_.find(lp->id) != plugins_.end()) {
            const std::string msg = "duplicate plugin id: " + lp->id;
            stopUnloadOne(*lp);
            for (std::size_t k = 0; k < loadedIds.size(); ++k) {
                const std::string id = loadedIds[loadedIds.size() - 1 - k];
                stopUnloadOne(*plugins_[id]);
                plugins_.erase(id);
            }
            return Result::error(Status::AlreadyExists, msg);
        }
        loadedIds.push_back(lp->id);
        plugins_[lp->id] = std::move(lp);
    }
    return Result::success();
}

// 按给定顺序依次启动插件，失败则回滚。
Result PluginManager::startInOrder(const std::vector<std::string> &order) {
    for (std::size_t i = 0; i < order.size(); ++i) {
        LoadedPlugin &lp = *plugins_[order[i]];
        Result r = startOne(lp);
        if (!r.ok()) {
            ctx_.logError("start failed: " + order[i] + " : " + r.message);
            for (std::size_t k = 0; k < i; ++k) {
                const std::string id = order[i - 1 - k];
                stopUnloadOne(*plugins_[id]);
            }
            for (std::size_t k = i; k < order.size(); ++k) {
                stopUnloadOne(*plugins_[order[k]]);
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
    Result r = loadPathsOnly(paths);
    if (!r.ok()) {
        return r;
    }
    std::vector<std::string> order;
    r = resolveLoadOrder(&order, preferredOrder);
    if (!r.ok()) {
        unloadAll();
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

    // 每个 DLL 只 LoadLibrary 一次：先全部 load+init，再按清单筛选并按清单顺序 start
    r = loadPathsOnly(discovered);
    if (!r.ok()) {
        return r;
    }

    std::vector<std::string> preferred;
    for (std::size_t i = 0; i < config.entries.size(); ++i) {
        const std::string id = matchConfiguredEntry(config.entries[i]);
        if (id.empty()) {
            unloadAll();
            return Result::error(Status::NotFound,
                                 "plugins.json 找不到插件: " + config.entries[i]);
        }
        for (std::size_t k = 0; k < preferred.size(); ++k) {
            if (preferred[k] == id) {
                unloadAll();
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
            stopUnloadOne(*plugins_[loaded[i]]);
            plugins_.erase(loaded[i]);
        }
    }

    std::vector<std::string> order;
    r = resolveLoadOrder(&order, &preferred);
    if (!r.ok()) {
        unloadAll();
        return r;
    }
    return startInOrder(order);
}

// 卸载指定 id 的插件（仍被依赖时拒绝）。
Result PluginManager::unloadPlugin(const std::string &pluginId) {
    std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(pluginId);
    if (it == plugins_.end()) {
        return Result::error(Status::NotFound, "plugin not found: " + pluginId);
    }
    // 若有其它插件依赖它则拒绝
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
    stopUnloadOne(*it->second);
    plugins_.erase(it);
    loadOrder_.erase(std::remove(loadOrder_.begin(), loadOrder_.end(), pluginId), loadOrder_.end());
    return Result::success();
}

// 按相反启动顺序卸载全部插件。
Result PluginManager::unloadAll() {
    for (std::size_t i = 0; i < loadOrder_.size(); ++i) {
        const std::string id = loadOrder_[loadOrder_.size() - 1 - i];
        std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.find(id);
        if (it != plugins_.end()) {
            stopUnloadOne(*it->second);
            plugins_.erase(it);
        }
    }
    // 兜底
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::iterator it = plugins_.begin();
         it != plugins_.end(); ++it) {
        stopUnloadOne(*it->second);
    }
    plugins_.clear();
    loadOrder_.clear();
    return Result::success();
}

// 返回已启动插件 id 列表（按启动顺序）。
std::vector<std::string> PluginManager::listPluginIds() const {
    return loadOrder_;
}

// 已装载进 map 的插件。std::map 按 id 排序，所以结果是字典序。
std::vector<std::string> PluginManager::listLoadedPluginIds() const {
    std::vector<std::string> ids;
    for (std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.begin();
         it != plugins_.end(); ++it) {
        ids.push_back(it->first);
    }
    return ids;
}

// 查询指定插件的生命周期状态。
PluginState PluginManager::pluginState(const std::string &pluginId) const {
    std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.find(pluginId);
    if (it == plugins_.end()) {
        return PluginState::Discovered;
    }
    return it->second->state;
}

// 按 id 查找已装载插件实例指针。
IPlugin *PluginManager::findPlugin(const std::string &pluginId) const {
    std::map<std::string, std::unique_ptr<LoadedPlugin> >::const_iterator it = plugins_.find(pluginId);
    if (it == plugins_.end()) {
        return 0;
    }
    return it->second->instance;
}

}  // namespace simfw
