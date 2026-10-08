// =============================================================================
// 【示例 / 测试】DummySimple.ned —— 可被 createModule 挂上的最小 simple
//
// package 与 C++：
//   package simengine.tests;          ← 全名 simengine.tests.DummySimple
//   @namespace(models) 在 tests/package.ned
//   C++ class models::DummySimple，Define_Module 在 test_module_dyn.exe
//
// PauseHost：写在 DummyDynScenario 静态列表里，负责 pause。
// DummySimple：不要写进场景 submodules，由测试 / 插件运行中 create。
// =============================================================================

package simengine.tests;

simple PauseHost
{
    parameters:
        @display("i=block/timer");
}

simple DummySimple
{
    parameters:
        // createModule(..., params) 里 params["tag"] 会写到这里
        string tag = default("");
        @display("i=block/simple");
}
