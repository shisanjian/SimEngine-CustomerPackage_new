// ============================================================
// 【教学飞机】AircraftPlatform.ned —— 简单运动目标
//
// 对应 C++：models::AircraftPlatform
// 这是 RadarScenario 里的“被探测飞机”：只有位置和周期移动，
// 不挂雷达/通信/火控（那些在 CombatAircraft 里）。
//
// 无 gates：雷达靠遍历父网络 + dynamic_cast + getter 读位置。
// 不要和 CombatAircraft 搞混：
//   AircraftPlatform = 教学用扁平 simple
//   CombatAircraft   = 作战体系 compound（里面有 core 和一堆组件）
// ============================================================

package simengine.platform;

simple AircraftPlatform
{
    parameters:
        // 业务编号，探测日志里显示，例如 AC-NEAR
        string platformId = default("AC-001");
        // 初始纬度（度，北纬为正）
        double latitude = default(39.92);
        // 初始经度（度，东经为正）
        double longitude = default(116.45);
        // 初始高度（米）
        double altitudeM = default(8000);
        // 航向（度）：0=正北，90=正东，180=正南，270=正西
        double headingDeg = default(90);
        // 地速（米/秒）
        double speedMps = default(250);
        // 位置更新周期（仿真秒）。到点用 GeoUtils::moveByHeading 推进一步
        double moveInterval @unit(s) = default(1s);
}
