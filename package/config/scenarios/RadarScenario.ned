// ============================================================
// 【教学场景】RadarScenario.ned —— 两部雷达对比 + 两架飞机
//
// 网络全名 simengine.scenarios.RadarScenario；短名 RadarScenario 亦可：
//   SimHost.exe models RadarScenario 20
//
// 结构（全部是扁平 simple，没有 compound，没有门连线）：
//   radarBlocking     Radar            阻塞：submit 后 get() 等齐
//   radarNonBlocking  RadarNonBlocking 非阻塞：submit 后 poll 轮询
//   aircraftNear      AircraftPlatform 近处飞机，应被 50km 半径探到
//   aircraftFar       AircraftPlatform 远处飞机，应显示“超出探测半径”
//
// 两部雷达同站址（北京附近 39.90, 116.40）、同半径 50km，
// 方便对照同一时刻两种等待策略的日志差异。
//
// 距离粗算：
//   AC-NEAR 纬度 39.95，与雷达差 0.05° ≈ 5.6km  → 半径内
//   AC-FAR  纬度 40.50，与雷达差 0.60° ≈ 67km   → 半径外
// ============================================================

package simengine.scenarios;

// 一行导入 simengine 下全部子包（含任意深度）。启用时把下面几行 import 注释掉即可。
// import simengine.**;
import simengine.platform.*;
import simengine.sensors.*;

network RadarScenario
{
    submodules:
        // ---- 阻塞雷达：算完之前仿真线程不往下走 ----
        radarBlocking: Radar {
            radarId = "RADAR-BJ-BLOCK";
            latitude = 39.90;
            longitude = 116.40;
            rangeKm = 50;
            scanInterval = 1s;
        }

        // ---- 非阻塞雷达：先提交任务，仿真时钟可继续走 ----
        radarNonBlocking: RadarNonBlocking {
            radarId = "RADAR-BJ-ASYNC";
            latitude = 39.90;
            longitude = 116.40;
            rangeKm = 50;
            scanInterval = 1s;
            // 0.001s 问一次 future 是否 ready
            pollInterval = 0.001s;
        }

        // ---- 近处目标：应打印【探测到】----
        aircraftNear: AircraftPlatform {
            platformId = "AC-NEAR";
            latitude = 39.95;
            longitude = 116.40;
            altitudeM = 6000;
            headingDeg = 90;
            speedMps = 200;
            moveInterval = 1s;
        }

        // ---- 远处目标：应打印【未探测到】（超出 50km）----
        aircraftFar: AircraftPlatform {
            platformId = "AC-FAR";
            latitude = 40.50;
            longitude = 116.40;
            altitudeM = 9000;
            headingDeg = 180;
            speedMps = 250;
            moveInterval = 1s;
        }
}
