// ============================================================
// 【平台外壳】CombatPlatforms.ned
//
// 本文件声明 compound（复合模块）：自己没有 C++ 类，只是“盒子”，
// 身体/机动在本包；雷达、电台、火控、导引头 import 其它包后仍用短名。
//
// 对应 AFSIM：一座平台 = 实体 + 若干挂载组件。
//
// 继承：
//   PlatformShell              底座：core + nav + comm
//     ├─ CombatAircraft        再挂 radar + fireControl + c2
//     └─ MissilePlatform       再挂 seeker（仿真中途动态 create）
//
// parent.xxx 的含义：
//   场景（CombatScenario）给外壳设的参数，在这里转交给内部子模块。
//   例如 CombatAircraft.radarRangeKm → radar.rangeKm
//
// 动态导弹：
//   不写在 CombatScenario 的 submodules 里。
//   FireControl 发射时按本文件的 MissilePlatform 类型现场 create。
// ============================================================

package simengine.platform;

import simengine.comm.CommRadio;
import simengine.sensors.RadarSensor;
import simengine.weapons.FireControl;
import simengine.weapons.Seeker;

// ------------------------------------------------------------
// 所有平台的公共外壳。一般不直接在场景里写 PlatformShell，
// 而是写它的派生类型 CombatAircraft / MissilePlatform。
// 无 C++ @class：OMNeT++ 用通用 cModule 当容器。
// ------------------------------------------------------------
module PlatformShell
{
    parameters:
        // ---- 身份（转给 core）----
        // 无 default：场景里必须给。全网唯一
        string platformId;
        // 阵营 red / blue
        string side = default("red");
        // 上级 platformId；空 = 无上级
        string commandSuperior = default("");
        // aircraft 或 missile
        string platformKind = default("aircraft");
        // 导弹用：锁定目标、发射平台；飞机保持默认空即可
        string targetId = default("");
        string shooterId = default("");

        // ---- 运动学（转给 core）----
        // 无 default：场景必须给初始经纬度
        double latitude;
        double longitude;
        double altitudeM = default(8000);
        double headingDeg = default(90);
        double speedMps = default(250);
        double moveInterval @unit(s) = default(1s);

        // ---- 电台半径（转给 comm.rangeKm）----
        double commRangeKm = default(200);

        // ---- 导弹碰炸（转给 core；飞机用不到但参数仍在）----
        double killRadiusKm = default(0.15);
        double maxFlightTime @unit(s) = default(60s);

    submodules:
        // 平台身体。实例名必须是 core，因为组件里写死了 getSubmodule("core")
        core: PlatformCore {
            platformId = parent.platformId;
            side = parent.side;
            commandSuperior = parent.commandSuperior;
            platformKind = parent.platformKind;
            targetId = parent.targetId;
            shooterId = parent.shooterId;
            latitude = parent.latitude;
            longitude = parent.longitude;
            altitudeM = parent.altitudeM;
            headingDeg = parent.headingDeg;
            speedMps = parent.speedMps;
            moveInterval = parent.moveInterval;
            killRadiusKm = parent.killRadiusKm;
            maxFlightTime = parent.maxFlightTime;
        }
        // 导航。实例名必须是 nav，与 sendLocal("nav") 一致
        nav: NavigationComponent {
            componentId = "nav";
        }
        // 通信。实例名必须是 comm，与 findSibling("comm") 一致
        comm: CommRadio {
            componentId = "comm";
            rangeKm = parent.commRangeKm;
        }
}

// ------------------------------------------------------------
// 作战飞机 = 底座 + 雷达 + 火控 + C2。
// 场景里写 commander: CombatAircraft { ... } 就是在实例化本类型。
// 下面新参数是飞机才有的；底座参数（platformId、经纬度等）从 PlatformShell 继承。
// 改继承参数的默认值时不要重复写类型，只写：名字 = default(值);
// ------------------------------------------------------------
module CombatAircraft extends PlatformShell
{
    parameters:
        // 覆盖底座默认：明确这是飞机不是导弹
        platformKind = default("aircraft");

        // ---- 雷达（转给 radar 子模块）----
        double radarRangeKm = default(80);
        double radarScanInterval @unit(s) = default(1s);

        // ---- 火控（转给 fireControl）----
        int magazine = default(0);
        string assignedTarget = default("");
        string missileIdPrefix = default("");
        double missileSpeedMps = default(800);
        // -1s = 必须等 C2 命令，不自动发射
        double autoLaunchTime @unit(s) = default(-1s);
        double launchDelay @unit(s) = default(2s);

        // ---- C2（转给 c2）----
        string orderSubordinate = default("");
        string orderTarget = default("");
        // -1s = 本机不向下属下令（攻击机、目标机用这个）
        double issueOrderTime @unit(s) = default(-1s);

    submodules:
        // 在继承来的 core/nav/comm 之外，再挂三件机载设备
        radar: RadarSensor {
            componentId = "radar";
            rangeKm = parent.radarRangeKm;
            scanInterval = parent.radarScanInterval;
        }
        fireControl: FireControl {
            componentId = "fireControl";
            magazine = parent.magazine;
            assignedTarget = parent.assignedTarget;
            missileIdPrefix = parent.missileIdPrefix;
            missileSpeedMps = parent.missileSpeedMps;
            autoLaunchTime = parent.autoLaunchTime;
            launchDelay = parent.launchDelay;
        }
        c2: CommandControl {
            componentId = "c2";
            orderSubordinate = parent.orderSubordinate;
            orderTarget = parent.orderTarget;
            issueOrderTime = parent.issueOrderTime;
        }
}

// ------------------------------------------------------------
// 导弹平台 = 底座 + 导引头。
// 不出现在 CombatScenario 静态列表里，由 DynamicSpawner 按本类型名查找并 create。
// 动态创建时会写入 platformId/lat/lon/targetId/speedMps 等外壳参数，
// 再经上面 PlatformShell 的 parent.xxx 传到 core。
// ------------------------------------------------------------
module MissilePlatform extends PlatformShell
{
    parameters:
        // 覆盖底座：这是导弹，core 会走碰炸和超时自毁逻辑
        platformKind = default("missile");
        // 导弹默认更快、步进更密（覆盖底座的 250m/s、1s）
        speedMps = default(800);
        moveInterval = default(0.2s);

        // ---- 导引头（本类型新增，转给 seeker）----
        double seekerRangeKm = default(40);
        double seekInterval @unit(s) = default(0.2s);
        bool catchUpSkip = default(true);
        double catchUpBehindTicks = default(2);

    submodules:
        seeker: Seeker {
            componentId = "seeker";
            seekerRangeKm = parent.seekerRangeKm;
            seekInterval = parent.seekInterval;
            catchUpSkip = parent.catchUpSkip;
            catchUpBehindTicks = parent.catchUpBehindTicks;
        }
}
