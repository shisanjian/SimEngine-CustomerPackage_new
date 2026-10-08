// =============================================================================
// 【优先级测试】PriorityProbe.ned —— 对应 C++：models::PriorityProbe
//
// 无门、无参数：次数与优先级都在 C++ initialize 里写死，便于断言顺序。
// =============================================================================
package simengine.tests;

simple PriorityProbe
{
    parameters:
        @display("i=block/timer");
}
