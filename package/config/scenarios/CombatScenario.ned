// ============================================================
// 【作战场景】CombatScenario.ned
//
// 作用：
//   声明一场可运行的 OMNeT++ 网络：红方指挥机 + 红方攻击机 + 蓝方目标机。
//   演示三件事——
//     1) 平台 compound（CombatAircraft）挂载雷达/通信/导航/火控/C2
//     2) 平台之间的指挥链（commandSuperior）
//     3) 仿真进行到一半时，火控动态 create 一枚 MissilePlatform
// 说明文档：doc/作战场景逐步讲解.md 、 doc/作战体系说明.md
//
// 拓扑（无 NED connections：组件用 sendDirect，不靠门连线）：
//
//     RED-CMD（指挥机，无弹药，t=3s 下令）
//        │ commandSuperior 指向上级
//        ▼
//     RED-STK（攻击机，弹舱 1 枚，接到命令后 t=5s 发射）
//
//     BLUE-TGT（蓝方目标，被雷达跟踪，被导弹攻击）
//
// 导弹不写在本文件的 submodules 里。
//   发射瞬间由 FireControl → PlatformCore → DynamicSpawner
//   在网络根下 create("missile_1")，类型是 MissilePlatform。
//
// 仿真时间线（单位：仿真秒；realtimeScale=1 时约等于墙钟秒）：
//   t=0      三架飞机 initialize：core 登记到 PlatformRegistry，组件就绪
//   t=1 起   各机雷达按 1s 周期扫描；航迹送本机火控，并经通信报给上级 C2
//   t=3      RED-CMD 的 C2 向 RED-STK 火控发 ENGAGE_ORDER（目标 BLUE-TGT）
//   t=5      RED-STK 火控延迟 launchDelay=2s 后动态创建导弹 MSL-STK-1
//   t=5~24   导弹导引头跟踪蓝机，导航改航向，core 推进位置
//   t≈24.2   距离 < killRadiusKm 判定命中：蓝机被摧毁，导弹 compound 被拆除
//
// 地理关系（北京附近，便于对照雷达教学场景）：
//   RED-CMD  (39.90, 116.40)  指挥机
//   RED-STK  (39.92, 116.42)  在指挥机东北侧数公里
//   BLUE-TGT (40.05, 116.55)  在红方东北约 18km，向西飞（航向 270）
//   导弹速度 800m/s，飞行约 20s 量级即可到达
//
// 怎么运行（全名 simengine.scenarios.CombatScenario；短名 CombatScenario 亦可）：
//   SimHost.exe models CombatScenario 40
//   第三个参数 40 = 仿真时间上限（秒）。太短则导弹还没命中就结束。
//
// 参数从哪来：
//   本文件只覆盖 CombatAircraft / PlatformShell 对外暴露的参数。
//   未写出的项使用 CombatPlatforms.ned 里的 default。
//   平台内部子模块（core/radar/comm/...）由 CombatAircraft 用 parent.xxx 向下传递。
// ============================================================

package simengine.scenarios;

// 一行导入 simengine 下全部子包（含任意深度）。启用时把下面几行 import 注释掉即可。
// import simengine.**;
import simengine.platform.*;
import simengine.sensors.*;
import simengine.weapons.*;

network CombatScenario
{
    // --------------------------------------------------------
    // submodules：网络根下的静态子模块（仿真开始时就存在）
    // 语法：实例名: NED类型 { 参数覆盖 }
    // 实例名（commander/striker/target）是 OMNeT++ 模块全名的一部分；
    // 业务识别用的是 platformId，组件查找、指挥链、导引头都认 platformId。
    // 本场景没有 connections：不把门连在一起。
    // --------------------------------------------------------
    submodules:

        // ====================================================
        // 红方指挥机 RED-CMD
        // 角色：C2。自己不带弹（magazine=0），靠下令让下属攻击。
        // 挂载（来自 CombatAircraft）：core + nav + comm + radar + fireControl + c2
        // ====================================================
        commander: CombatAircraft {
            // ---- 平台身份与指挥链 ----
            // 平台业务 ID，必须全网唯一；注册表、通信、命令都用这个字符串
            platformId = "RED-CMD";
            // 阵营：red / blue。雷达默认不报同阵营（detectFriendly=false）
            side = "red";
            // 空字符串 = 没有上级，本机是指挥链顶端
            commandSuperior = "";

            // ---- 初始运动学（写入内部 core）----
            // 纬度（度，北纬为正）
            latitude = 39.90;
            // 经度（度，东经为正）
            longitude = 116.40;
            // 高度（米），本演示距离计算只用经纬度，高度仅作状态
            altitudeM = 9000;
            // 航向（度）：0=正北，90=正东。指挥机向东巡航
            headingDeg = 90;
            // 地速（米/秒）
            speedMps = 180;
            // 位置更新周期（仿真秒）。core 每到点按航向推进一步
            moveInterval = 1s;

            // ---- 通信 / 雷达（传给 comm、radar 子模块）----
            // 电台作用距离（公里）。指挥机与攻击机相距约 3km，200km 足够转发航迹和命令
            commRangeKm = 200;
            // 机载雷达探测半径（公里）。蓝机约 21km，必须大于该距离才能在 t=1 探到
            radarRangeKm = 120;

            // ---- 火控：指挥机不发射 ----
            // 弹舱数量。0 = 即使误收到交战命令也不会 create 导弹
            magazine = 0;

            // ---- C2：到点向下属下达交战命令 ----
            // 仿真绝对时刻。>=0 才调度；本机 t=3s 发 ENGAGE_ORDER
            issueOrderTime = 3s;
            // 命令接收方的 platformId，必须与攻击机 platformId 一致
            orderSubordinate = "RED-STK";
            // 交战目标的 platformId，写入命令报文的 targetId，交给下属火控
            orderTarget = "BLUE-TGT";
        }

        // ====================================================
        // 红方攻击机 RED-STK
        // 角色：下属射手。雷达报航迹给上级，接到 ENGAGE 后延迟发射 1 枚导弹。
        // ====================================================
        striker: CombatAircraft {
            // ---- 平台身份与指挥链 ----
            platformId = "RED-STK";
            side = "red";
            // 指向上级 platformId。initialize 阶段会打印“上级=RED-CMD（已解析）”
            // 雷达航迹会经 comm 转发到该上级的 c2 组件
            commandSuperior = "RED-CMD";

            // ---- 初始运动学：位于指挥机东北侧，向东北飞（航向 45）----
            latitude = 39.92;
            longitude = 116.42;
            altitudeM = 8000;
            headingDeg = 45;
            speedMps = 250;
            moveInterval = 1s;

            // ---- 通信 / 雷达 ----
            // 与指挥机、蓝机都要能通；150km 覆盖本场景全部距离
            commRangeKm = 150;
            // 攻击机雷达半径。蓝机初始约 18km，80km 可稳定跟踪
            radarRangeKm = 80;

            // ---- 火控：本机是唯一带弹的飞机 ----
            // 可发射次数。每成功 create 一枚导弹减 1
            magazine = 1;
            // 导弹 platformId 前缀，实际 ID 为 MSL-STK-1、MSL-STK-2…
            missileIdPrefix = "MSL-STK-";
            // 导弹地速（米/秒），写入动态创建的 MissilePlatform.speedMps
            missileSpeedMps = 800;
            // 自动发射时刻。-1s 表示关闭：必须等 C2 的 ENGAGE_ORDER，不靠定时自己打
            autoLaunchTime = -1s;
            // 收到交战命令后再等这么久才发射。t=3 收到命令 + 2s → t=5 发射
            launchDelay = 2s;

            // ---- C2：攻击机不向下级下令 ----
            // -1s = 不调度 orderEvent，本机 c2 只可能收航迹/发射回执，不发命令
            issueOrderTime = -1s;
        }

        // ====================================================
        // 蓝方目标机 BLUE-TGT
        // 角色：被探测、被锁定、被攻击。同样是 CombatAircraft，只是参数改成“无弹、无指挥”。
        // 命中后 core.setAlive(false)，雷达停止扫描，平台仍留在网络里直到仿真结束。
        // ====================================================
        target: CombatAircraft {
            // ---- 平台身份：蓝方，无上级 ----
            platformId = "BLUE-TGT";
            side = "blue";
            commandSuperior = "";

            // ---- 初始运动学：在红方东北约 18km，向西飞（航向 270=正西）----
            // 与红方相向接近，缩短导弹飞行时间
            latitude = 40.05;
            longitude = 116.55;
            altitudeM = 7000;
            headingDeg = 270;
            speedMps = 200;
            moveInterval = 1s;

            // ---- 通信 / 雷达：蓝机也能探红方，用于对照“敌我识别”----
            commRangeKm = 150;
            // 60km 能探到两架红机；导弹飞近后蓝雷达也会报 MSL-STK-1
            radarRangeKm = 60;

            // ---- 不带弹、不下令：只当目标 ----
            magazine = 0;
            issueOrderTime = -1s;
        }
}
