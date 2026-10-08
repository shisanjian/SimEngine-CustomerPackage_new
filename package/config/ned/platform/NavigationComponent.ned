// ============================================================
// 【导航】NavigationComponent.ned
// C++：models::NavigationComponent
// 收到 kind=CK_GUIDANCE 后调用 core.setHeadingDeg。
// ============================================================

package simengine.platform;

simple NavigationComponent extends ComponentBase
{
    parameters:
        componentId = default("nav");
        @class(NavigationComponent);
}
