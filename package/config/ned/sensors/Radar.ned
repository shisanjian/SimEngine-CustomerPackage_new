// ============================================================
// 【教学雷达】Radar.ned —— 独立地面雷达（阻塞版）
//
// 对应 C++：models::Radar（Radar.h / Radar.cc）
// 这是 RadarScenario 用的“单独一部雷达”，不是飞机上挂的 RadarSensor。
//
// 行为：每个 scanInterval
//   1) 遍历父网络，收集全部 AircraftPlatform 快照
//   2) 把每个目标 submit 到全局线程池算距离
//   3) future.get() 在仿真线程上阻塞等到算完
//   4) 打印探测结果，再 scheduleAt 下一拍
//
// 无 gates：不跟飞机连线，靠扫描兄弟模块。
// 运行场景：RadarScenario
// ============================================================

package simengine.sensors;

simple Radar
{
    parameters:
        // 日志里区分多部雷达，例如 RADAR-BJ-BLOCK
        string radarId = default("RADAR-01");
        // 雷达站址纬度（度）
        double latitude = default(39.90);
        // 雷达站址经度（度）
        double longitude = default(116.40);
        // 探测半径（公里）。目标 Haversine 距离 > 此值视为未探测到
        double rangeKm = default(80);
        // 扫描周期（仿真秒）。@unit(s) 允许写 1s / 500ms
        double scanInterval @unit(s) = default(1s);
}
