/**
 * @file FixturePlugin.inc
 * @brief 验收插件夹具的共用实现。每个动态库只改编译宏，逻辑相同。
 *
 * 包含这个文件之前必须已经定义：
 *   FIXTURE_ID        插件标识，例如 "gtest.plug.base"
 *   FIXTURE_VERSION   版本文字，例如 "1.2.0"
 * 可选：
 *   FIXTURE_DEP_COUNT 大于 0 时填写一个依赖
 *   FIXTURE_DEP_ID    被依赖插件的标识
 *   FIXTURE_DEP_MIN   要求的最低版本
 *   FIXTURE_ABI       不定义时用宿主当前的 ABI 版本
 *   FIXTURE_FAIL_INIT 只要定义了，onInit 就返回失败
 *
 * 每次 onLoad、onInit、onStart、onStop、onUnload 都会往宿主目录的 life.log 追加一行。
 * 测试读这个文件，看谁先初始化、谁先停止。
 */

#include "simfw/IPlugin.h"  // 插件基类、清单、结果码

#include <fstream>  // 往 life.log 追加文字
#include <string>   // 拼日志路径和失败原因

#ifndef FIXTURE_ID
#error FIXTURE_ID       // 没有插件标识就停止编译，避免生成一个空名字的插件
#endif
#ifndef FIXTURE_VERSION
#error FIXTURE_VERSION  // 没有版本同样不能生成清单
#endif
#ifndef FIXTURE_DEP_COUNT
#define FIXTURE_DEP_COUNT 0  // 默认没有依赖
#endif
#ifndef FIXTURE_ABI
#define FIXTURE_ABI simfw::kPluginAbiVersion  // 默认和当前头文件的 ABI 一致
#endif

namespace accfix {

/**
 * @brief 往宿主目录的 life.log 追加一行“标识 + 步骤”。
 * @param ctx 插件上下文。为空时无法知道宿主目录，直接返回。
 * @param step 步骤名，例如 "onInit"。
 */
void trace(simfw::IPluginContext *ctx, const char *step) {
    if (!(ctx)) {                                              // 还没 onLoad，或者已经 onUnload
        return;
    }
    const std::string path = ctx->hostDirectory() + "/life.log";  // 日志放在这次测试的临时宿主目录
    std::ofstream out(path.c_str(), std::ios::app);               // app 表示追加，不覆盖前面的步骤
    out << FIXTURE_ID << " " << step << "\n";                     // 一行一个步骤，测试按行号比较先后
}

/**
 * @brief 夹具插件。八个动态库都是这个类，靠宏区分标识和行为。
 */
class FixturePlugin : public simfw::IPlugin {
public:
    virtual ~FixturePlugin(void) {}
    /** @brief 返回本动态库在包含前写死的标识。 */
    virtual const char *id(void) const override { return FIXTURE_ID; }
    /** @brief 返回当前生命周期状态。查询用例用它确认已经在运行。 */
    virtual simfw::PluginState state(void) const override { return state_; }
    /**
     * @brief 动态库已经装入后调用。这里只保存上下文，不启动业务。
     * @param ctx 宿主提供的目录、日志和总线。
     * @return 总是成功。
     */
    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override {
        ctx_ = &ctx;                                  // 记下上下文，后面的步骤还要用宿主目录
        state_ = simfw::PluginState::Loaded;         // 状态变成已装入
        trace(&ctx, "onLoad");                       // 记下这一步
        return simfw::Result::success();
    }

    /**
     * @brief 初始化。定义了 FIXTURE_FAIL_INIT 时故意失败。
     * @return 失败时原因是“标识 + 初始化被拒绝”；成功时没有错误文字。
     */
    virtual simfw::Result onInit(void) override {
        trace(ctx_, "onInit");                       // 不论成败都先记下，测试能看到它走到了初始化
#ifdef FIXTURE_FAIL_INIT
        state_ = simfw::PluginState::Faulted;        // 标记为出错
        return simfw::Result::error(simfw::Status::Failed,
                                    std::string(FIXTURE_ID) + " 初始化被拒绝");  // 原因里带标识
#else
        state_ = simfw::PluginState::Initialized;    // 正常夹具初始化完成
        return simfw::Result::success();
#endif
    }

    /**
     * @brief 开始运行。
     * @return 总是成功，并把状态改成 Running。
     */
    virtual simfw::Result onStart(void) override {
        trace(ctx_, "onStart");
        state_ = simfw::PluginState::Running;
        return simfw::Result::success();
    }

    /**
     * @brief 停止运行。卸载整组插件时，依赖别人的应比被依赖的先停。
     * @return 总是成功。
     */
    virtual simfw::Result onStop(void) override {
        trace(ctx_, "onStop");
        state_ = simfw::PluginState::Stopped;
        return simfw::Result::success();
    }

    /**
     * @brief 卸下插件对象之前调用。清空上下文指针，避免之后再写日志。
     * @return 总是成功。
     */
    virtual simfw::Result onUnload(void) override {
        trace(ctx_, "onUnload");                     // 仍用卸下前的上下文写最后一行
        state_ = simfw::PluginState::Stopped;
        ctx_ = nullptr;                                    // 之后不能再访问宿主
        return simfw::Result::success();
    }

private:
    simfw::IPluginContext *ctx_ = nullptr;                         // onLoad 之前是空的
    simfw::PluginState state_ = simfw::PluginState::Discovered;  // 刚被创建、还没装入
};

/**
 * @brief 填写并返回本插件的清单。
 * @return 指向函数内部静态清单的指针。调用者不要 delete。
 *
 * 静态对象只构造一次。宿主每装一次都会再调用这个函数，字段会被重新赋值。
 */
const simfw::PluginManifest *makeManifest(void) {
    static simfw::PluginDependency deps[1];   // 最多放一个依赖；没有依赖时不使用它
    static simfw::PluginManifest m;           // 清单本体，指针字段指向宏里的字符串
    m.id = FIXTURE_ID;                        // 唯一标识
    m.name = FIXTURE_ID;                      // 显示名这里就用标识
    m.version = FIXTURE_VERSION;              // 版本文字
    m.description = "验收测试夹具";            // 固定说明
    m.abiVersion = FIXTURE_ABI;               // 坏 ABI 夹具会把它改成 1
#if defined(_WIN32)
    m.os = "windows";                         // Windows 上的动态库
#else
    m.os = "linux";                           // 麒麟等 Linux 上的动态库
#endif
    m.arch = simfw::hostArch();               // 按编译目标填写 x86_64 或 aarch64
#if defined(__clang__)
    m.compiler = "mingw-clang";               // 当前 Windows 工具链是 Clang
#elif defined(__GNUC__)
    m.compiler = "gcc";                       // 麒麟上的 GCC
#else
    m.compiler = "unknown";                   // 其它编译器没有单独的名字
#endif
#ifdef NDEBUG
    m.buildType = "Release";                  // 定义了 NDEBUG 就是发布构建
#else
    m.buildType = "Debug";                    // 否则是调试构建
#endif
#if FIXTURE_DEP_COUNT > 0
    deps[0].id = FIXTURE_DEP_ID;              // 依赖谁
    deps[0].minVersion = FIXTURE_DEP_MIN;     // 对方至少要这个版本
    deps[0].optional = false;                 // 缺少就不能继续装
    m.dependencies = deps;                    // 清单指向这一项
    m.dependencyCount = 1;
#else
    m.dependencies = nullptr;                       // 没有依赖数组
    m.dependencyCount = 0;
#endif
    return &m;                                // 返回静态对象的地址
}

/**
 * @brief 创建一个夹具插件对象。
 * @return 新对象。宿主用完后调用 destroyPlugin。
 */
simfw::IPlugin *createPlugin(void) { return new FixturePlugin(); }

/**
 * @brief 销毁 createPlugin 返回的对象。
 * @param plugin 要删除的插件。这里的夹具不会传入空指针。
 */
void destroyPlugin(simfw::IPlugin *plugin) { delete plugin; plugin = nullptr; }

}  // namespace accfix

/**
 * @brief 导出三个 C 函数：读清单、创建、销毁。
 *
 * 宿主按函数名 simfw_plugin_manifest 等去找。缺了这一行，动态库能编过，但装不上。
 */
SIMFW_DECLARE_PLUGIN(accfix::makeManifest, accfix::createPlugin, accfix::destroyPlugin)
