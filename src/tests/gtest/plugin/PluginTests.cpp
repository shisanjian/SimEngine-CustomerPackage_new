/**
 * @file PluginTests.cpp
 * @brief 验收协议 1.2 插件管理。
 *
 * 夹具动态库在 bin/gtest_plugins。每条用例只把需要的库拷到临时目录，
 * 避免和产品插件一起装载。宿主目录也用临时目录，这样不会读到 config/plugins.json。
 *
 * 断言按协议核对版本说明、依赖查询、初始化顺序、循环依赖和失败日志。
 */

#include "LoggerGuard.h"
#include "TestFs.h"                  // 临时目录、拷贝动态库、读 life.log
#include "simfw/PluginManager.h"     // 被测的插件管理器
#include "simlogger/SimLogger.h"
#include "simlogger/sinks/ILogSink.h"

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

/**
 * @brief 把日志行收进内存，用来检查失败时有没有写日志。
 */
class CaptureSink : public simlogger::ILogSink {
public:
    virtual ~CaptureSink(void) {}
    /**
     * @brief 保存已经排好版的一行。
     * @param record 原始记录。本接收器只看排好版的文字，所以不使用它。
     * @param formatted 一行日志。
     */
    virtual void write(const simlogger::LogRecord &record, const std::string &formatted) override {
        lines.push_back(formatted);
        (void)record;                                    // 明确不用原始记录，避免编译器提示未使用
    }

    /** @brief 没有缓冲要刷。 */
    virtual void flush(void) override {}
    /** @brief 接收器名字。 */
    virtual const char *name(void) const override { return "acc-capture"; }
    std::vector<std::string> lines;  // 收到的每一行
};

/** @brief 整个进程共用的日志接收器。 */
std::shared_ptr<CaptureSink> g_capture;

/**
 * @brief 日志还没初始化时打开它，并挂上内存接收器。
 */
void ensureLogger(void) {
    if (simlogger::SimLogger::instance().isInitialized()) {
        return;                                          // 别的用例已经开过
    }
    simlogger::LoggerConfig cfg;
    cfg.logDirectory = acctest::makeTempDir("pluglog");
    cfg.consoleEnabled = false;
    cfg.fileEnabled = true;
    cfg.asyncEnabled = false;
    cfg.globalLevel = simlogger::LogLevel::Info;
    ASSERT_TRUE(simlogger::SimLogger::instance().initialize(cfg));
    g_capture.reset(new CaptureSink());
    simlogger::SimLogger::instance().addSink(g_capture);
}

/**
 * @brief 拼出夹具动态库的完整路径。
 * @param outputName 不带后缀的库名，例如 GTestPlugB_base。
 * @return Windows 下以 .dll 结尾，麒麟下以 .so 结尾。
 */
std::string libraryFile(const char *outputName) {
    return std::string(ACC_PLUGIN_DIR) + "/" + outputName + acctest::librarySuffix();
}

/**
 * @brief 把列出的库拷进临时目录下的 plugins。
 * @param outputs 要拷贝的库名，不含后缀。
 * @return 临时宿主目录。plugins 是它的子目录。
 *
 * 每次只拷需要的几个，避免把坏夹具和好夹具放在一起误装。
 */
std::string stagePlugins(const std::vector<const char *> &outputs) {
    const std::string host = acctest::makeTempDir("host");  // 这一次装载用的宿主根
    const std::string dir = host + "/plugins";
    EXPECT_TRUE(acctest::makeDirs(dir));
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        const std::string from = libraryFile(outputs[i]);   // 编译产物里的原件
        const std::string to = dir + "/" + outputs[i] + acctest::librarySuffix();
        EXPECT_TRUE(acctest::copyFile(from, to)) << from;   // 拷贝失败时把源路径打出来
    }
    return host;
}

/**
 * @brief 计算某个词出现在第几行。行号从 0 开始。
 * @param text life.log 的全部内容。
 * @param needle 要找的一段，例如 "gtest.plug.base onInit"。
 * @return 找到时的行号。找不到返回 -1。
 */
int lineIndex(const std::string &text, const std::string &needle) {
    const std::string::size_type pos = text.find(needle);
    if (pos == std::string::npos) {
        return -1;
    }
    int line = 0;
    for (std::string::size_type i = 0; i < pos; ++i) {
        if (text[i] == '\n') {
            ++line;                                      // 目标之前有几个换行，它就在第几行
        }
    }
    return line;
}

/**
 * @brief 内存日志里有没有某一段文字。
 * @param needle 要找的词，例如插件标识或“初始化被拒绝”。
 * @return 任意一行包含它就返回 true。接收器还没建时返回 false。
 */
bool logHas(const std::string &needle) {
    if (!(g_capture)) {
        return false;
    }
    for (std::size_t i = 0; i < g_capture->lines.size(); ++i) {
        if (g_capture->lines[i].find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

/**
 * @brief 版本满足时可以装配。版本过低或依赖缺失时阻止装配，并反馈插件标识和原因。
 *
 * ABI 不一致同样阻止装配。标识写在「插件校验失败」这句里。
 */
TEST(AccPlugin, CompatibilityCheck) {
    SCOPED_TRACE("插件兼容性校验");
    ensureLogger();
    {
        const std::string host = stagePlugins({"GTestPlugB_base", "GTestPlugA_need"});  // 版本满足的一对
        simfw::PluginManager manager;
        manager.setHostDirectory(host);
        const simfw::Result ok = manager.loadDirectory(host + "/plugins");
        EXPECT_TRUE(ok.ok()) << ok.message;             // 应能装上
        manager.unloadAll();
    }
    {
        const std::string host = stagePlugins({"GTestPlugB_base", "GTestPlugLow"});  // Low 要求 9.0.0
        simfw::PluginManager manager;
        manager.setHostDirectory(host);
        const simfw::Result low = manager.loadDirectory(host + "/plugins");
        EXPECT_FALSE(low.ok());
        EXPECT_EQ(low.status, simfw::Status::VersionMismatch);  // 状态应是版本不匹配
        EXPECT_NE(low.message.find("gtest.plug.base"), std::string::npos) << low.message;  // 被依赖方的标识
        EXPECT_NE(low.message.find("gtest.plug.low"), std::string::npos)
            << "版本过低时应同时写出声明依赖的插件。实际：" << low.message;
    }
    {
        const std::string host = stagePlugins({"GTestPlugMissing"});  // 依赖一个不存在的插件
        simfw::PluginManager manager;
        manager.setHostDirectory(host);
        const simfw::Result missing = manager.loadDirectory(host + "/plugins");
        EXPECT_FALSE(missing.ok());
        EXPECT_EQ(missing.status, simfw::Status::DependencyMissing);
        EXPECT_NE(missing.message.find("gtest.plug.absent"), std::string::npos) << missing.message;  // 缺的是谁
        EXPECT_NE(missing.message.find("gtest.plug.missing"), std::string::npos) << missing.message; // 谁在要它
    }
    {
        simfw::CheckReport report;
        const simfw::Result bad = simfw::PluginManager().checkPlugin(libraryFile("GTestPlugBadAbi"), &report);
        EXPECT_FALSE(bad.ok());                          // ABI 写成 1，应被拒绝
        EXPECT_NE(bad.message.find("gtest.plug.badabi"), std::string::npos) << bad.message;
    }
}

/**
 * @brief 已加载插件可以查询标识。卸载后列表里不再有它。
 */
TEST(AccPlugin, QueryIdAppearsAndDisappears) {
    SCOPED_TRACE("插件信息查询中的标识");
    const std::string host = stagePlugins({"GTestPlugB_base"});
    simfw::PluginManager manager;
    manager.setHostDirectory(host);
    ASSERT_TRUE(manager.loadPlugin(libraryFile("GTestPlugB_base")).ok());  // 直接装编译产物，不经临时拷贝也行
    const std::vector<std::string> ids = manager.listLoadedPluginIds();
    ASSERT_EQ(ids.size(), 1U);
    EXPECT_EQ(ids[0], "gtest.plug.base");
    EXPECT_EQ(manager.pluginState("gtest.plug.base"), simfw::PluginState::Running);  // 装载成功后应在运行
    ASSERT_TRUE(manager.unloadPlugin("gtest.plug.base").ok());
    EXPECT_TRUE(manager.listLoadedPluginIds().empty());  // 卸完后名单为空
}

/**
 * @brief 已加载插件可以查到版本和依赖。卸掉之后查不到。
 *
 * 基础插件版本 1.2.0，没有依赖。need 版本 1.0.0，依赖 base，最低 1.0.0。
 */
TEST(AccPlugin, QueryVersionAndDependencies) {
    SCOPED_TRACE("插件信息查询中的版本和依赖");
    const std::string host = stagePlugins({"GTestPlugB_base", "GTestPlugA_need"});
    simfw::PluginManager manager;
    manager.setHostDirectory(host);
    ASSERT_TRUE(manager.loadDirectory(host + "/plugins").ok());

    simfw::PluginInfo base;
    ASSERT_TRUE(manager.pluginInfo("gtest.plug.base", &base));
    EXPECT_EQ(base.id, "gtest.plug.base");
    EXPECT_EQ(base.version, "1.2.0");
    EXPECT_EQ(base.state, simfw::PluginState::Running);
    EXPECT_TRUE(base.dependencies.empty());                 // 基础插件自己不依赖别人

    simfw::PluginInfo need;
    ASSERT_TRUE(manager.pluginInfo("gtest.plug.need", &need));
    EXPECT_EQ(need.version, "1.0.0");
    ASSERT_EQ(need.dependencies.size(), 1U);
    EXPECT_EQ(need.dependencies[0].id, "gtest.plug.base");
    EXPECT_EQ(need.dependencies[0].minVersion, "1.0.0");
    EXPECT_FALSE(need.dependencies[0].optional);

    EXPECT_FALSE(manager.pluginInfo("gtest.plug.absent", &base));  // 没装过的标识查不到
    ASSERT_TRUE(manager.unloadPlugin("gtest.plug.need").ok());
    ASSERT_TRUE(manager.unloadPlugin("gtest.plug.base").ok());
    EXPECT_FALSE(manager.pluginInfo("gtest.plug.base", &base));    // 卸掉之后版本和依赖都不再返回
}

/**
 * @brief 运行中可以加载。没有人依赖时可以卸载。仍被依赖时拒绝卸载并说明原因。
 */
TEST(AccPlugin, LoadAndRefuseUnloadWhileRequired) {
    SCOPED_TRACE("插件动态加载与卸载");
    const std::string host = stagePlugins({"GTestPlugB_base", "GTestPlugA_need"});
    simfw::PluginManager manager;
    manager.setHostDirectory(host);
    ASSERT_TRUE(manager.loadDirectory(host + "/plugins").ok());
    EXPECT_EQ(manager.pluginState("gtest.plug.need"), simfw::PluginState::Running);
    const simfw::Result blocked = manager.unloadPlugin("gtest.plug.base");  // need 还依赖它
    EXPECT_FALSE(blocked.ok());
    EXPECT_NE(blocked.message.find("gtest.plug.need"), std::string::npos) << blocked.message;  // 原因里指出谁还在用
    EXPECT_EQ(manager.pluginState("gtest.plug.base"), simfw::PluginState::Running);  // 拒绝卸载后它仍在运行
    ASSERT_TRUE(manager.unloadPlugin("gtest.plug.need").ok());   // 先卸依赖方
    ASSERT_TRUE(manager.unloadPlugin("gtest.plug.base").ok());   // 再卸被依赖方
    EXPECT_TRUE(manager.listLoadedPluginIds().empty());
}

/**
 * @brief 按顺序完成加载、初始化、启动、停止、卸载。重复装载应返回明确失败。
 *
 * 初始化失败有单独用例。这里核对 life.log 里的先后，以及重复装载。
 * 对外没有「跳过初始化直接启动」的接口，所以那一条不另写调用。
 */
TEST(AccPlugin, LifecycleOrderAndRepeatLoad) {
    SCOPED_TRACE("插件初始化及运行控制");
    const std::string host = stagePlugins({"GTestPlugB_base", "GTestPlugA_need"});
    simfw::PluginManager manager;
    manager.setHostDirectory(host);
    ASSERT_TRUE(manager.loadDirectory(host + "/plugins").ok());
    const std::string life = acctest::readFile(host + "/life.log");  // 夹具把每个步骤追加在这里
    const int baseInit = lineIndex(life, "gtest.plug.base onInit");
    const int needInit = lineIndex(life, "gtest.plug.need onInit");
    const int baseStart = lineIndex(life, "gtest.plug.base onStart");
    const int needStart = lineIndex(life, "gtest.plug.need onStart");
    ASSERT_GE(baseInit, 0);                              // 四行都必须找得到，否则后面的先后比较没有意义
    ASSERT_GE(needInit, 0);
    ASSERT_GE(baseStart, 0);
    ASSERT_GE(needStart, 0);
    // 文件名是 A_need 在前、B_base 在后。被依赖方仍应先初始化。
    EXPECT_LT(baseInit, needInit) << "初始化顺序应是依赖顺序。life.log:\n" << life;
    EXPECT_LT(baseStart, needStart) << life;            // 启动也应是被依赖方在前
    ASSERT_TRUE(manager.unloadAll().ok());
    const std::string after = acctest::readFile(host + "/life.log");  // 卸载后又追加了停止行
    const int needStop = lineIndex(after, "gtest.plug.need onStop");
    const int baseStop = lineIndex(after, "gtest.plug.base onStop");
    EXPECT_LT(needStop, baseStop) << after;             // 停止时依赖方在前，和启动相反

    simfw::PluginManager again;
    again.setHostDirectory(host);
    ASSERT_TRUE(again.loadPlugin(libraryFile("GTestPlugB_base")).ok());
    const simfw::Result repeat = again.loadPlugin(libraryFile("GTestPlugB_base"));  // 同一库再装一次
    EXPECT_FALSE(repeat.ok()) << "重复装载应返回明确失败。实际：" << repeat.message;
}

/**
 * @brief 识别循环依赖。加载和启动时被依赖方在前；停止和卸载时依赖方在前。
 *
 * 版本过低和依赖缺失在兼容性用例里。这里只核对循环依赖的提示里有没有两边的标识。
 */
TEST(AccPlugin, DependencyCycleNamesThePlugins) {
    SCOPED_TRACE("插件依赖管理");
    const std::string host = stagePlugins({"GTestPlugCycleA", "GTestPlugCycleB"});
    simfw::PluginManager manager;
    manager.setHostDirectory(host);
    const simfw::Result cycle = manager.loadDirectory(host + "/plugins");
    EXPECT_FALSE(cycle.ok());
    EXPECT_EQ(cycle.status, simfw::Status::CyclicDependency);
    EXPECT_NE(cycle.message.find("gtest.plug.cycle.a"), std::string::npos)
        << "循环依赖的说明里应有插件标识。实际：" << cycle.message;
    EXPECT_NE(cycle.message.find("gtest.plug.cycle.b"), std::string::npos)
        << "循环依赖的说明里应有插件标识。实际：" << cycle.message;
}

/**
 * @brief 能查到加载和运行状态。初始化失败时，日志里应有插件标识和原因。
 *
 * 单文件 loadPlugin 和目录装载失败时，日志里都要有插件标识和「初始化被拒绝」。
 */
TEST(AccPlugin, StateQueryAndFailureLog) {
    SCOPED_TRACE("插件状态查询");
    ensureLogger();
    if (g_capture) {
        g_capture->lines.clear();                        // 只看这一条用例新产生的日志
    }
    const std::string host = stagePlugins({"GTestPlugB_base"});
    simfw::PluginManager manager;
    manager.setHostDirectory(host);
    ASSERT_TRUE(manager.loadPlugin(libraryFile("GTestPlugB_base")).ok());
    EXPECT_EQ(manager.pluginState("gtest.plug.base"), simfw::PluginState::Running);
    manager.unloadAll();

    const simfw::Result failed = manager.loadPlugin(libraryFile("GTestPlugFailInit"));  // onInit 故意失败
    EXPECT_FALSE(failed.ok());
    EXPECT_NE(failed.message.find("gtest.plug.failinit"), std::string::npos) << failed.message;
    EXPECT_NE(failed.message.find("初始化被拒绝"), std::string::npos) << failed.message;
    EXPECT_TRUE(logHas("gtest.plug.failinit"))
        << "loadPlugin 初始化失败应写入插件标识。返回值里有：" << failed.message;
    EXPECT_TRUE(logHas("初始化被拒绝"))
        << "loadPlugin 初始化失败的日志里应有原因。返回值里有：" << failed.message;

    if (g_capture) {
        g_capture->lines.clear();                        // 下面只看目录装载新写的日志
    }
    const std::string failHost = stagePlugins({"GTestPlugFailInit"});
    simfw::PluginManager directory;
    directory.setHostDirectory(failHost);
    const simfw::Result fromDir = directory.loadDirectory(failHost + "/plugins");
    EXPECT_FALSE(fromDir.ok());
    EXPECT_TRUE(logHas("gtest.plug.failinit")) << "目录装载失败日志里应有插件标识";
    EXPECT_TRUE(logHas("初始化被拒绝")) << "目录装载失败日志里应有原因";
}
