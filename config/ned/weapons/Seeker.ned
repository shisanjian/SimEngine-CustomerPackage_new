// ============================================================
// 【导引头】Seeker.ned
// C++：models::Seeker
// 只挂在 MissilePlatform 上。周期算航向，sendLocal("nav", GUIDANCE)。
// ============================================================

package simengine.weapons;

import simengine.platform.ComponentBase;

simple Seeker extends ComponentBase
{
    parameters:
        componentId = default("seeker");
        double seekerRangeKm = default(40);
        double seekInterval @unit(s) = default(0.2s);
        bool catchUpSkip = default(true);
        double catchUpBehindTicks = default(2);
        @class(Seeker);
}
