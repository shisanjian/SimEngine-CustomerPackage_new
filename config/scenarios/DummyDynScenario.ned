// =============================================================================
// 【示例 / 测试】DummyDynScenario —— 静态只有 PauseHost，DummySimple 运行中再挂
//
// 跑法：test_module_dyn.exe（不要用 SimHost 启本场景：PauseHost 不在 simengine.dll）
// =============================================================================

package simengine.scenarios;

import simengine.tests.*;

network DummyDynScenario
{
    submodules:
        host: PauseHost;  // 远期 keepAlive，保持 Running；create 在运行中异步入队
        // DummySimple 不在这里：main 里 createModule("", "...DummySimple", "added", ...)
}
