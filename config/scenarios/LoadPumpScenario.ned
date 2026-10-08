// =============================================================================
// 【负载测试】LoadPumpScenario.ned
//
// 给 SimulationEngine::start("simengine.scenarios.LoadPumpScenario") 使用。
// 包必须是 simengine.scenarios：OmnetAdapter 对短名会补这个前缀。
//
// 拓扑极简：只有一个子模块 pump，没有 connections。
// 所有负载都在 LoadPump 对自身的 scheduleAt 上，不经过门。
// =============================================================================
package simengine.scenarios;

import simengine.tests.*;  // 引入 simple LoadPump

network LoadPumpScenario
{
    submodules:
        pump: LoadPump;  // 实例名任意；类型必须是已 import 的 LoadPump
}
