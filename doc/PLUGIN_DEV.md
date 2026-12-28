# 插件开发（eventpp 总线）

从零建一个 DLL 的逐步说明见 [创建新插件.md](创建新插件.md)。下文是接口与总线细节。

## 通信方式

进程内事件总线：`ctx.eventBus()`（基于 eventpp::EventQueue）。

- **无序列化**：直接传 C++ 结构体（`shared_ptr` 持有）
- **异步**：`publish` 入队即返回；回调在总线工作线程
- **优先级**：`publish(msg, simapi::EventPriority::High)`，数值越小越先；省略则与旧代码一样按入队顺序（FIFO）

消息类型定义见 `src/include/simapi/BusEvents.h`（每个类型有静态 `topic()`）。优先级档位见 `src/include/simapi/EventPriority.h`。

### 当前全部消息类型

| 类型 | 主题 | 发布方 | 订阅方 |
|------|------|--------|--------|
| `simapi::StateEvent` | `simengine/state` | simengine.core | sample.echo |
| `simapi::HeartbeatEvent` | `simengine/heartbeat` | simengine.core | sample.echo |
| `simapi::ClockModeEvent` | `simengine/clock_mode` | 任意插件 | simengine.core |
| `simapi::HostQuitEvent` | `simhost/quit` | 任意插件 / Ctrl+C | SimHost |
| `simapi::PluginLoadRequest` | `simhost/plugin_load` | 任意插件 | SimHost 主线程 |
| `simapi::PluginUnloadRequest` | `simhost/plugin_unload` | 任意插件 | SimHost 主线程 |
| `simapi::PluginOpResultEvent` | `simhost/plugin_op_result` | SimHost | 请求方 |
| `simapi::EchoAckEvent` | `sample/echo_ack` | sample.echo | simengine.core |
| `simapi::CreateModuleEvent` | `simengine/create_module` | 任意插件 | simengine.core |
| `simapi::DeleteModuleEvent` | `simengine/delete_module` | 任意插件 | simengine.core |
| `simapi::ModuleOpResultEvent` | `simengine/module_op_result` | simengine.core | 请求方 |

运行中装卸插件的调用顺序、禁止事项和风险见 [插件热插拔.md](插件热插拔.md)。

`StateEvent.state` 类型为 `simengine::SimulationState`：`Created` / `Initialized` / `Running` / `Paused` / `Stopped` / `Error`（可用 `simapi::simulationStateName()` 转字符串）。

`EchoAckEvent` 内含嵌套结构与常用数据类型示例：`bool`/`int32`/`int64`/`float`/`double`/`enum`/`string`、嵌套 `EchoTarget`/`EchoVec3`、`vector`、`map`、定长数组。

运行中增删 NED 模块（**不必 pause、不必自建线程**，入队后下一帧 flush）：

- 控制：`createModule` / `deleteModule` 立刻返回；成功路径见之后的 `lastCreatedModulePath`
- 或不拿接口指针：发布 `CreateModuleEvent` / `DeleteModuleEvent`，flush 后回执 `ModuleOpResultEvent`
- 查询树：`listModules` / `moduleExists` / `getModuleInfo`（要稳定快照仍建议先 pause）
- 内部线程：仿真工作线程 flush；总线工作线程回调。插件若有轮询/耗时计算，用 `ctx.threadPool().submit(...)`，不要 `new std::thread`

**带注释的可运行示例：**

| 示例 | 路径 | 说明 |
|------|------|------|
| 测试（直接调引擎） | `src/tests/test_module_dyn/` | `test_module_dyn.exe`：异步 create / delete `DummySimple` |
| 插件（接口 + 总线） | `EchoPlugin::startDynModuleDemo()` | SimHost 启动 `sample.echo` 后自动跑；类型是 `DynDemoSimple`（在 `libsimengine.dll`） |
| 可动态挂上的 simple | `src/models/samples/DynDemoSimple.cc` | 给 SimHost / 插件 create 用 |
| 测试用 simple | `src/tests/test_module_dyn/PauseHost.cc` | `DummySimple` 只编进测试 exe |

`kSimulationControlIid` 当前为 `simengine.ISimulationControl/2.5`。

### 发布 / 订阅示例

```cpp
#include "simapi/BusEvents.h"
#include "simapi/EventPriority.h"

// 发布
ctx.eventBus().publish(
    simapi::StateEvent(simengine::SimulationState::Running, "running"));

// 需要插队时（与 cMessage 相同：数值越小越先）
ctx.eventBus().publish(simapi::HostQuitEvent("done"), simapi::EventPriority::Urgent);

// 订阅（建议在 onInit）
auto h = ctx.eventBus().subscribe<simapi::StateEvent>(
    [](const simapi::StateEvent &ev) {
      // ev.state: Created/Initialized/Running/Paused/Stopped/Error
      // simapi::simulationStateName(ev.state)
    });

// 卸载时退订
ctx.eventBus().unsubscribe(simapi::StateEvent::topic(), h);
```

自定义消息：写结构体 + `static const char *topic()`，两端 `#include` 同一头文件即可。

宿主 `SimHost` 常驻事件循环；仿真结束不退出。退出条件：总线上收到 `simapi::HostQuitEvent`（主题 `simhost/quit`）。Ctrl+C 也会发布该消息。任意插件可：

```cpp
ctx.eventBus().publish(simapi::HostQuitEvent("done"));
```

## 最小插件步骤

1. 在 `src/plugins/` 下新建文件夹，放入 `.cpp` / `.h`（实现 `IPlugin`）
2. 在 `src/plugins/CMakeLists.txt` 增加一行，**填写插件名**（源文件自动从文件夹收集）：

```cmake
simengine_add_plugin(MyPlugin DIR my_plugin_folder)
# DIR 可省略（默认=插件名）；默认链接 simfw + simapi
```

3. `onInit` 里 `subscribe`；需要时 `publish`
4. `abiVersion` = `simfw::kPluginAbiVersion`（当前 **3**）
5. `config/plugins.json` 登记插件 id
6. 重新 cmake 配置

需要引擎库时：

```cmake
simengine_add_plugin(MyPlugin DIR my_plugin
  LINK_LIBS simfw simengine simapi
  DEFINES OMNETPPLIBS_IMPORT WITH_NETBUILDER
)
```

参考：`src/plugins/sample_echo_plugin/`、`src/plugins/sim_engine_plugin/`。

## 编译

MinGW clang（与 OMNeT 一致），勿用 MSVC。  
`scripts\generate_vs2022.bat` → 打开 `SimEngine.sln`，工作目录 `build\...\bin`。
