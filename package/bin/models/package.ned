// ============================================================
// 【包配置】package.ned
//
// 本文件必须放在 NED 源目录（运行时的 models/）根下。
// OMNeT++ 加载该目录时会先读它，用来约定：
//   本目录里所有 simple 模块的 C++ 类，默认落在命名空间 models 中。
//
// 对应关系举例：
//   NED：simple Radar          →  C++：class models::Radar
//   NED：simple PlatformCore   →  C++：class models::PlatformCore
//
// C++ 侧还要用 Define_Module(类名) 注册，缺一不可。
// 派生 simple 若写了 @class(Foo)，则实例化 Foo 而不是基类。
//
// 本仓库没有写 `package xxx;`，因此网络名就是裸名：
//   CombatScenario / RadarScenario / TutorialScenario
// 启动时：SimHost.exe models CombatScenario 40
// ============================================================
@namespace(models);
