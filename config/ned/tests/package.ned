package simengine.tests;
@namespace(models);

// =============================================================================
// 【测试】NED 包：simengine.tests
//
// 本目录是主 NED Root（config/ned）下的子包，随 loadModels(config/ned) 一起加载。
// @namespace(models) 必须与 C++ namespace models、各测试模块的 Define_Module 一致。
// C++ 不编进 libsimengine.dll：只有对应测试 exe 能实例化本包类型。
//   DummySimple / PauseHost → test_module_dyn.exe（插件请用 simengine.samples.DynDemoSimple）
// =============================================================================
