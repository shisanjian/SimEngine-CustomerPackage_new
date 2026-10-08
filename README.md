# SimEngine

基础仿真引擎（OMNeT++ 嵌入）+ 插件化宿主。

## 目录结构

```text
src/
  apps/simhost/        宿主可执行文件源码（SimHost）
  libs/simfw/          插件框架库（管理器 + EventBus）
  libs/simengine/      仿真引擎库（引擎 + OMNeT 适配层）
  models/              仿真模型 C++（编进 libsimengine.dll）
  plugins/             可装载插件（DLL 源码；装载清单见 config/）
config/                运行配置：plugins.json + logger.json + ned/（NED 场景与类型）
cmake/                 FindOMNeTPP、工具链、公共 CMake 助手
doc/                   全部说明文档（Markdown）
package/               预编译演示包（无需本机构建即可跑）
scripts/               生成 VS2022、打开演示等脚本
third_party/           OMNeT++ 6.0.3 精简 SDK、eventpp
tools/                 捆绑 MinGW clang 工具链
vs2022/                生成的 Makefile 工程（勿手改，用脚本重生）
build/                 构建输出（可删除）
```

## 快速开始

**客户交付包**

目录：`H:\20S_liuPro\project\SimEngine-CustomerPackage`  
重新打包：`scripts\make_customer_package.ps1`。默认刷新交付内容并**保留已有** `tools\`；需要覆盖工具链时加 `-IncludeTools`。

**预编译演示**

```bat
open_demo.bat
```

或进入交付包的 `package\` 运行 `run_radar.bat` / `run_tutorial.bat` / `run_combat.bat`。

**开发构建（VS2022）**

```bat
scripts\generate_vs2022.bat
```

打开根目录 `SimEngine.sln`，配置选 `Debug | x64`，启动项为 **SimHost**。

解决方案资源管理器分组：

- `01_Libraries` — `simfw`、`simengine`（依赖库）
- `02_Plugins` — `SimEnginePlugin`、`SampleEchoPlugin`（插件）
- `app` — `SimHost`（宿主）

断点调试说明见 [doc/调试说明.md](doc/调试说明.md)。文档总目录：[doc/README.md](doc/README.md)。从零看仓库请从 [doc/新手入门.md](doc/新手入门.md) 开始。

**命令行示例**

```bat
cd /d build\vs2022-mingw-debug\bin
SimHost.exe models RadarScenario 20
SimHost.exe models TutorialScenario 5
SimHost.exe models CombatScenario 40
```

`CombatScenario` 演示平台挂载组件、指挥链，以及仿真中途动态创建带导引头的导弹。逐步讲解见 [doc/作战场景逐步讲解.md](doc/作战场景逐步讲解.md)，对照表见 [doc/作战体系说明.md](doc/作战体系说明.md)。教学场景见 [doc/教学模型说明.md](doc/教学模型说明.md)。

（第一个参数 `models` 是别名，实际加载 `<产物根>/config/ned`，与 `bin` 同级。）

## 架构要点

| 产物 | 职责 |
|------|------|
| `SimHost.exe` | 只按 `config/plugins.json` 装载/生命周期管理插件 |
| `simfw.dll` | 插件管理 + 进程内消息总线 |
| `simengine.dll` | 引擎核心；由引擎插件链接 |
| `SimEnginePlugin.dll` | 导出 `ISimulationControl` |
| `SampleEchoPlugin.dll` | 示例：选场景、异步启动、总线观察结束态 |

开发说明：[doc/PLUGIN_DEV.md](doc/PLUGIN_DEV.md)  
客户演示：[doc/客户演示说明.md](doc/客户演示说明.md)

## 工具链说明

本仓库 OMNeT++ 库为 **MinGW/clang（GNU ABI）**，不能与 MSVC `cl.exe` 直接链接。  
请使用 `scripts/generate_vs2022.bat` 或 CMake Preset `windows-mingw-debug` / `windows-mingw-release`。
