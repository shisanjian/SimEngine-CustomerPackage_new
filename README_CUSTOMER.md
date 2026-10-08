# SimEngine 客户交付包

**重要：** 链接须用 MinGW clang（与 OMNeT SDK ABI 一致），不要用 VS 自带 MSVC `cl.exe`。

详细说明见 [doc/README.md](doc/README.md)、[doc/客户演示说明.md](doc/客户演示说明.md)。PDF 见 `pdf/`。

## 包内容

- `package/` 预编译演示（可直接运行，无需编译）
- `src/` 源码
- `third_party/omnetpp-6.0.3` OMNeT++ 精简 SDK
- `third_party/eventpp` 事件总线头文件
- `tools/win32.x86_64` MinGW clang + ninja（编译 / generate_vs2022 需要；打包时默认保留已有目录）
- `cmake/` / `scripts/` / `doc/` / `pdf/` / `config/`

## 仅演示（现场最快）

进入 `package/`，双击：

- `run_radar.bat` 雷达探测
- `run_tutorial.bat` 教学模块 / 门连线
- `run_combat.bat` 指挥链 + 动态导弹

进程常驻；Ctrl+C 退出。

`package/config/ned` 只含运行所需 `.ned` 和 `tutorial_config.xml`（不含 .cc/.h）。命令行第一个参数 `models` 会解析到这里。

## 编译 / VS 调试

1. 确认根目录有 `tools/win32.x86_64`
2. `scripts/generate_vs2022.bat`
3. 打开 `SimEngine.sln`，Debug | x64，启动项 SimHost，工作目录 `build/vs2022-mingw-debug/bin`

## 注意

- 不要删除 `tools/`、`third_party/omnetpp-6.0.3`、`third_party/eventpp`
- 不要用“仅 MSVC”工具集新建 CMake 工程
- 旧版 `docs/` 已改为 `doc/`
