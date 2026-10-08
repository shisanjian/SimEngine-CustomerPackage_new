// ============================================================
// 【空网络】EmptyNetwork.ned
//
// 只有网络根，submodules 为空。
// 作战飞机不写在这里。Echo 插件先 startPaused 本网络（仿真时间停在 0），
// 再按 CombatScenario.ned 里的参数动态 create CombatAircraft，最后 resume。
// ============================================================

package simengine.scenarios;

network EmptyNetwork
{
}
