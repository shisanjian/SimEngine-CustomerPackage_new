// ============================================================
// 【指挥控制】CommandControl.ned
// C++：models::CommandControl
// issueOrderTime>=0 时，到点向 orderSubordinate 的火控发 ENGAGE_ORDER。
// ============================================================

package simengine.platform;

simple CommandControl extends ComponentBase
{
    parameters:
        componentId = default("c2");
        string orderSubordinate = default("");
        string orderTarget = default("");
        double issueOrderTime @unit(s) = default(-1s);
        @class(CommandControl);
}
