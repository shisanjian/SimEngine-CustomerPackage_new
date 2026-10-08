// ============================================================
// 【教学雷达】RadarNonBlocking.ned —— 独立地面雷达（非阻塞版）
//
// 对应 C++：models::RadarNonBlocking
// 与 Radar 同一套探测算法，差别只在“等结果”的方式：
//   Radar            ：submit 之后 future.get()，仿真线程卡住，仿真时钟不走
//   RadarNonBlocking ：submit 立刻返回；用 pollEvent_ + wait_for(0) 轮询
//                     工作线程在算的时候，仿真时间仍可推进
//
// 无 gates。运行场景：RadarScenario（与阻塞雷达并排对比）
// ============================================================

package simengine.sensors;

simple RadarNonBlocking
{
    parameters:
        // 日志标识，例如 RADAR-BJ-ASYNC
        string radarId = default("RADAR-NB-01");
        // 雷达站址纬度（度）
        double latitude = default(39.90);
        // 雷达站址经度（度）
        double longitude = default(116.40);
        // 探测半径（公里）
        double rangeKm = default(80);
        // 两次扫描起始时刻的间隔（仿真秒）
        double scanInterval @unit(s) = default(1s);
        // 任务未齐时，隔多久再用 wait_for(0) 问一次 future（仿真时间）
        // 应远小于 scanInterval，否则轮询太稀、结果打印偏晚
        double pollInterval @unit(s) = default(0.001s);
}
