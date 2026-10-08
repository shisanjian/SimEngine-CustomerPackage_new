// ============================================================
// 【平台本体】PlatformCore.ned
//
// C++：models::PlatformCore
// 一座平台 compound 里必须有一个名为 core 的本模块。
// 职责：读运动学、登记 PlatformRegistry、周期移动；导弹还碰炸/超时自毁。
// ============================================================

package simengine.platform;

simple PlatformCore
{
    parameters:
        string platformId = default("PLT-001");
        string side = default("red");
        string commandSuperior = default("");
        string platformKind = default("aircraft");
        string targetId = default("");
        string shooterId = default("");
        double latitude = default(39.90);
        double longitude = default(116.40);
        double altitudeM = default(8000);
        double headingDeg = default(90);
        double speedMps = default(250);
        double moveInterval @unit(s) = default(1s);
        double killRadiusKm = default(0.15);
        double maxFlightTime @unit(s) = default(60s);
        @class(PlatformCore);
    gates:
        input in @loose;
}
