// ============================================================
// 【火控】FireControl.ned
// C++：models::FireControl
// 收到 ENGAGE_ORDER 后延迟发射，动态 create MissilePlatform。
// ============================================================

package simengine.weapons;

import simengine.platform.ComponentBase;

simple FireControl extends ComponentBase
{
    parameters:
        componentId = default("fireControl");
        int magazine = default(0);
        string assignedTarget = default("");
        string missileNedType = default("simengine.platform.MissilePlatform");
        string missileIdPrefix = default("");
        double missileSpeedMps = default(800);
        double missileKillRadiusKm = default(0.15);
        double missileMaxFlightTime @unit(s) = default(60s);
        double autoLaunchTime @unit(s) = default(-1s);
        double launchDelay @unit(s) = default(2s);
        @class(FireControl);
}
