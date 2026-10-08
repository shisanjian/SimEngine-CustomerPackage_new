// =============================================================================
// 【插件示例】DynDemoSimple.ned
//
// 给插件在仿真运行中动态 create / delete 用的最小 simple。
// 不要写进 CombatScenario 的静态 submodules——由 ISimulationControl::createModule
// 或总线 CreateModuleEvent 在运行中挂到网络根下。
//
// C++：models::DynDemoSimple（src/models/samples/DynDemoSimple.cc）
// 插件示例：EchoPlugin::startDynModuleDemo()（不必自建线程）
// 测试示例：test_module_dyn.exe（用的是 tests.DummySimple，不是本类型）
// =============================================================================

package simengine.samples;

simple DynDemoSimple
{
    parameters:
        // createModule 的 params["tag"] 会在 finalizeParameters 前写入
        string tag = default("");
        @display("i=block/simple");
}
