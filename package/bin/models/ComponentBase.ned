// ============================================================
// 【组件与平台本体】ComponentBase.ned
//
// 本文件只声明 simple（叶子模块），每个 simple 对应一个 C++ 类。
// 平台“外壳”（compound，里面再嵌套这些 simple）在 CombatPlatforms.ned。
//
// 继承关系（NED + C++ 必须一起看）：
//   ComponentBase
//     ├─ NavigationComponent   导航：收 GUIDANCE，改 core 航向
//     ├─ CommRadio             通信：按距离在平台间转发 CombatMessage
//     ├─ RadarSensor           雷达：扫描注册表，发航迹
//     ├─ FireControl           火控：接交战命令，动态 create 导弹
//     ├─ CommandControl        C2：到点向下属发 ENGAGE_ORDER
//     └─ Seeker                导引头：锁定目标，发 GUIDANCE
//   PlatformCore               不是组件，是平台“身体”（位置/注册/发射/碰炸）
//
// 重要：派生 simple 必须写 @class(自己的类名)。
//   否则 OMNeT++ 会沿用基类 ComponentBase 的 C++ 类型，
//   雷达/火控的 initialize 不会跑（CombatScenario 会“只有飞机在飞”）。
//
// 通信方式：不靠 network 里的 connections。
//   组件都有 input in（@loose 允许不连线），C++ 用 sendDirect(报文, 对方, "in")。
// ============================================================

// ------------------------------------------------------------
// 所有可挂载组件的 NED 基类。一般不单独实例化，只被 extends。
// C++：models::ComponentBase（hostPlatform / sendLocal / sendToPlatform）
// ------------------------------------------------------------
simple ComponentBase
{
    parameters:
        // 组件在本平台内的业务名；空则 C++ 用模块实例名（getName()）
        string componentId = default("");
        // 指定 C++ 类（配合 package.ned 的 @namespace(models)）
        @class(ComponentBase);
    gates:
        // 收作战报文；@loose = 场景里可以不连线（靠 sendDirect）
        input in @loose;
        // 预留出门，当前实现主要用 sendDirect，out 可以不连
        output out @loose;
}

// ------------------------------------------------------------
// 平台本体：一座平台 compound 里必须有一个名为 core 的本模块。
// C++：models::PlatformCore
// 职责：读运动学参数、登记 PlatformRegistry、周期移动；
//       导弹还负责碰炸判定和 deleteModule 拆除外壳。
// ------------------------------------------------------------
simple PlatformCore
{
    parameters:
        // 全网唯一的业务 ID。指挥链、通信、导引头都认这个，不是 NED 实例名
        string platformId = default("PLT-001");
        // 阵营：red / blue / neutral。雷达默认不报同阵营
        string side = default("red");
        // 上级平台的 platformId；空字符串 = 没有上级（指挥链顶端）
        string commandSuperior = default("");
        // aircraft=飞机（只飞）；missile=导弹（飞 + 碰炸 + 超时自毁）
        string platformKind = default("aircraft");
        // 导弹锁定的目标 platformId；飞机一般保持空
        string targetId = default("");
        // 发射本导弹的平台 ID；飞机一般保持空
        string shooterId = default("");
        // 初始纬度（度，北纬为正）
        double latitude = default(39.90);
        // 初始经度（度，东经为正）
        double longitude = default(116.40);
        // 高度（米）。当前距离计算只用经纬度，高度仅作状态/日志
        double altitudeM = default(8000);
        // 航向（度）：0=正北，90=正东，180=正南，270=正西
        double headingDeg = default(90);
        // 地速（米/秒）
        double speedMps = default(250);
        // 位置更新周期（仿真秒）。到点调用 GeoUtils::moveByHeading
        double moveInterval @unit(s) = default(1s);
        // 导弹杀伤半径（公里）。与目标距离 ≤ 此值视为命中
        double killRadiusKm = default(0.15);
        // 导弹最长飞行时间。超时仍未命中则自毁拆除。飞机不用
        double maxFlightTime @unit(s) = default(60s);
        @class(PlatformCore);
    gates:
        // 预留；当前火控通过 C++ 直接调 launchMissile()，不走这扇门
        input in @loose;
}

// ------------------------------------------------------------
// 导航组件。C++：models::NavigationComponent
// 收到 kind=CK_GUIDANCE 的报文后，调用 core.setHeadingDeg。
// ------------------------------------------------------------
simple NavigationComponent extends ComponentBase
{
    parameters:
        // 覆盖基类默认值；平台里实例名也是 nav，与 sendLocal("nav") 对应
        componentId = default("nav");
        @class(NavigationComponent);
}

// ------------------------------------------------------------
// 通信电台。C++：models::CommRadio
// 本平台其它组件 sendToPlatform 时，报文先到本模块 in 门：
//   宿平台是自己 → 再 sendDirect 给本平台 destComponent
//   宿平台是别人 → 查注册表、算距离，超 rangeKm 丢弃，否则转到对端 comm
// ------------------------------------------------------------
simple CommRadio extends ComponentBase
{
    parameters:
        componentId = default("comm");
        // 通信半径（公里）。两机距离大于此值则跨平台报文发不过去
        double rangeKm = default(200);
        @class(CommRadio);
}

// ------------------------------------------------------------
// 机载雷达（作战体系用，不是 RadarScenario 里那部独立雷达）。
// C++：models::RadarSensor
// 周期扫描 PlatformRegistry，敌方进半径则：
//   本平台 sendLocal("fireControl") 一份航迹
//   若有 commandSuperior，再经 comm 报到上级 c2
// ------------------------------------------------------------
simple RadarSensor extends ComponentBase
{
    parameters:
        componentId = default("radar");
        // 探测半径（公里）
        double rangeKm = default(80);
        // 扫描周期（仿真秒）
        double scanInterval @unit(s) = default(1s);
        // false=只报敌方；true=友军也报（演示一般关）
        bool detectFriendly = default(false);
        @class(RadarSensor);
}

// ------------------------------------------------------------
// 火控。C++：models::FireControl
// 收到 ENGAGE_ORDER 后等 launchDelay，再组 MissileLaunchSpec，
// 调 core.launchMissile → DynamicSpawner 动态创建导弹平台。
// autoLaunchTime>=0 时可不用 C2、到点自己打（本演示攻击机为 -1s，必须等命令）。
// ------------------------------------------------------------
simple FireControl extends ComponentBase
{
    parameters:
        componentId = default("fireControl");
        // 弹舱余弹。每成功发射一枚减 1；0 则无法发射
        int magazine = default(0);
        // 预分配目标 platformId。空则等航迹或 C2 命令填写
        string assignedTarget = default("");
        // 要动态创建的 NED 类型名，须与 CombatPlatforms.ned 中 module 名一致
        string missileNedType = default("MissilePlatform");
        // 导弹 platformId 前缀，例如 "MSL-STK-" → MSL-STK-1
        string missileIdPrefix = default("");
        // 写入新导弹的地速（米/秒）
        double missileSpeedMps = default(800);
        // 写入新导弹的杀伤半径（公里）
        double missileKillRadiusKm = default(0.15);
        // 写入新导弹的最长飞行时间
        double missileMaxFlightTime @unit(s) = default(60s);
        // 自动发射的仿真绝对时刻；-1s 表示关闭
        double autoLaunchTime @unit(s) = default(-1s);
        // 收到交战命令后再延迟多久才发射
        double launchDelay @unit(s) = default(2s);
        @class(FireControl);
}

// ------------------------------------------------------------
// 指挥控制。C++：models::CommandControl
// issueOrderTime>=0 时，到点向 orderSubordinate 的火控发 ENGAGE_ORDER。
// 下属为空则从注册表里找 commandSuperior==自己的第一架。
// ------------------------------------------------------------
simple CommandControl extends ComponentBase
{
    parameters:
        componentId = default("c2");
        // 命令接收方的 platformId，例如 "RED-STK"
        string orderSubordinate = default("");
        // 命令中的攻击目标 platformId，例如 "BLUE-TGT"
        string orderTarget = default("");
        // 下达命令的仿真绝对时刻；-1s = 本机 C2 不主动下令
        double issueOrderTime @unit(s) = default(-1s);
        @class(CommandControl);
}

// ------------------------------------------------------------
// 导弹导引头。C++：models::Seeker
// 只挂在 MissilePlatform 上。周期读 core.targetId，算航向，
// sendLocal("nav", GUIDANCE)。超出 seekerRangeKm 则本拍不更新航向。
// ------------------------------------------------------------
simple Seeker extends ComponentBase
{
    parameters:
        componentId = default("seeker");
        // 导引头作用距离（公里）。发射时目标约 18km，须大于该距离才能一开始就锁
        double seekerRangeKm = default(40);
        // 更新航向的周期。比飞机 moveInterval 更密，飞得更跟手
        double seekInterval @unit(s) = default(0.2s);
        // ---- 教程：可丢拍（只适用于周期自闹钟；下令/发射不要开）----
        // true：Wall 下若墙上已落后超过 catchUpBehindTicks 个周期，预约时跳过中间拍。
        // 本拍仍会 updateGuidance，丢掉的是“来不及算的那些中间周期”。
        // Logical 快速推演不跟墙钟，此开关不会跳拍。
        bool catchUpSkip = default(true);
        // 墙上落后达到几拍才跳。2 = 过了约两拍的墙钟才追赶（准时的一拍不跳）
        double catchUpBehindTicks = default(2);
        @class(Seeker);
}
