/**
 * @file PlatformCore.cc
 * @brief 平台“身体”：位置/航向/存活、名册登记、移动、导弹命中与拆除。
 *
 * 挂在 CombatAircraft / MissilePlatform 外壳里，实例名必须是 "core"。
 * 飞机只做匀速推进；导弹额外检测杀伤半径并 deleteModule 父 compound。
 */

#include "PlatformCore.h"          // 包含本类声明，提供 PlatformCore 成员与接口定义
#include "EngineInjectMessage.h"   // 插件 injectData 投递的字段报文

#include "weapons/DynamicSpawner.h"    // 包含动态生成器：launchMissile 转调 spawnMissile
#include "platform/GeoUtils.h"          // 包含地理工具：按航向推进、两点距离
#include "platform/PlatformRegistry.h"  // 包含平台名册：add / remove / find / subordinatesOf

#include "simapi/SteerBlob.h"
#include "simlogger/SimLogger.h"  // 统一日志
#include "simrecord/FactPublish.h"  // 机动和命中发到总线，由外部记录插件过滤后落盘

#include <cstring>

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime、Define_Module 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 PlatformCore 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 PlatformCore 注册到仿真内核，使 NED 中的 PlatformCore 能实例化
 */
Define_Module(PlatformCore);

/**
 * @brief 模块拆除时必须从名册拿掉，并取消自调度消息，避免野指针。
 *
 * finish 里也会 remove；析构再 remove 一次是安全的（找不到就忽略）。
 * 对象销毁时由 C++ 运行时调用，清理名册与定时消息
 */
PlatformCore::~PlatformCore(void) {
    PlatformRegistry::instance().remove(this);  // 从名册注销，雷达扫描不能再拿到本指针
    cancelAndDelete(moveEvent_);                // 取消并释放移动闹钟，可能仍在 FES
    moveEvent_ = nullptr;                       // 成员指针置空，避免悬空引用
    cancelAndDelete(selfDestructEvent_);        // 取消并释放导弹超时自毁闹钟
    selfDestructEvent_ = nullptr;               // 成员指针置空
    cancelAndDelete(destroyShellEvent_);        // 取消并释放命中后预约拆外壳闹钟
    destroyShellEvent_ = nullptr;               // 成员指针置空
}  // ~PlatformCore 结束

/**
 * @brief OMNeT 分阶段初始化。
 * @param stage 0=读参、登记、启动移动；1=打印指挥链上下级
 * 仿真初始化时由内核按阶段调用
 */
void PlatformCore::initialize(int stage) {
    if (stage == 0) {  // 先于组件 stage0 完成登记，雷达 stage1 扫表才看得到
        platformId_ = par("platformId").stdstringValue();          // 从参数读取业务 ID，作为名册主键
        commandSuperior_ = par("commandSuperior").stdstringValue();  // 读取上级平台 ID，可空
        targetId_ = par("targetId").stdstringValue();              // 读取导弹锁定目标 ID；飞机可空
        shooterId_ = par("shooterId").stdstringValue();            // 读取导弹射手 ID，仅日志用
        side_ = parseForceSide(par("side").stdstringValue());      // 解析阵营字符串为 red/blue 枚举
        kind_ = parsePlatformKind(par("platformKind").stdstringValue());  // 解析平台种类：aircraft/missile
        latitude_ = par("latitude");       // 读取初始纬度（度）
        longitude_ = par("longitude");     // 读取初始经度（度）
        altitudeM_ = par("altitudeM");     // 读取高度（米），本演示不参与距离
        headingDeg_ = par("headingDeg");   // 读取航向（度）
        speedMps_ = par("speedMps");       // 读取地速（米/秒）
        killRadiusKm_ = par("killRadiusKm");  // 读取导弹引爆半径（公里）；飞机不用
        moveInterval_ = par("moveInterval");  // 读取每拍推进的仿真间隔
        maxFlightTime_ = par("maxFlightTime");  // 读取导弹超时时间；0 表示不启自毁
        alive_ = true;  // 出生即标记为存活

        PlatformRegistry::instance().add(this);  // 写入 platformId → this 到全局名册
        registered_ = true;                      // 标记已登记，finish 里据此决定是否 remove

        SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 初始化 kind="  // 向控制台打印平台 ID 与种类
                  << par("platformKind").stdstringValue() << " 阵营="  // 续写 NED 中的 platformKind 字符串
                  << forceSideName(side_) << " 位置=(" << latitude_ << ", "  // 续写阵营名与纬度
                  << longitude_ << ") 航向=" << headingDeg_ << " 速度=" << speedMps_  // 续写经度、航向、速度
                  << "米/秒 上级=" << (commandSuperior_.empty() ? "无" : commandSuperior_)  // 续写上级 ID 或“无”
                  << "\n"  // 换行结束本行日志
                  << std::flush;  // 立即刷新标准输出缓冲区

        moveEvent_ = new cMessage("moveEvent");                 // 在堆上创建自调度移动闹钟
        scheduleAt(simTime() + moveInterval_, moveEvent_);      // 安排一个周期后第一次推进

        if ((kind_ == PlatformKind::Missile) && (maxFlightTime_ > SIMTIME_ZERO)) {  // 若是导弹且配置了超时
            selfDestructEvent_ = new cMessage("selfDestructEvent");  // 创建燃料/时间耗尽自毁闹钟
            scheduleAt(simTime() + maxFlightTime_, selfDestructEvent_);  // 安排到点未命中则拆弹
        }  // 导弹自毁定时设置结束
        return;  // stage0 结束，不落入 stage1 逻辑
    }  // stage == 0 分支结束

    if (stage == 1) {  // 此时所有平台都应已 add，指挥链可以互相 find
        std::vector<PlatformCore *> subs =  // 名册里把本机当上级的那些平台
            PlatformRegistry::instance().subordinatesOf(platformId_);  // 查 commandSuperior==我的那些平台
        if (!(subs.empty())) {  // 若存在至少一名下属
            SIM_INFO(simlogger::LogCategory::Model) << "[指挥链] " << platformId_ << " 下属=";  // 打印指挥链横幅与本平台 ID
            for (size_t i = 0; i < subs.size(); ++i) {  // 遍历全部下属
                if (i > 0) {  // 第二个及以后的下属前加逗号
                    SIM_INFO(simlogger::LogCategory::Model) << ",";  // 多个下属用逗号隔开
                }  // 逗号分隔判断结束
                SIM_INFO(simlogger::LogCategory::Model) << subs[i]->platformId();  // 打印第 i 个下属的 platformId
            }  // 下属列表打印循环结束
            SIM_INFO(simlogger::LogCategory::Model) << "\n" << std::flush;  // 换行并刷新输出
        }  // 有下属时的打印结束
        if (!(commandSuperior_.empty())) {  // 若配置了上级 ID
            PlatformCore *cmd = PlatformRegistry::instance().find(commandSuperior_);  // 在名册里查上级 core
            SIM_INFO(simlogger::LogCategory::Model) << "[指挥链] " << platformId_ << " 上级=" << commandSuperior_  // 打印本平台与上级 ID
                      << (cmd ? " （已解析）" : " （仿真中尚未找到，可能稍后出现）")  // 续写是否已在名册中找到
                      << "\n"  // 换行
                      << std::flush;  // 刷新输出
        }  // 有上级 ID 时的打印结束
    }  // stage == 1 分支结束
}  // initialize 结束

/**
 * @brief 入门消息：移动 / 导弹超时自毁 / 命中后拆外壳。
 * @param msg 三种自消息之一；其它则 delete
 * 每当有消息送达本模块时由内核调用
 */
void PlatformCore::handleMessage(cMessage *msg) {
    if (msg == moveEvent_) {  // 若是推进闹钟（复用同一对象，不要 delete）
        if (alive_) {  // 本平台仍存活
            advanceMotion();  // 按航向走一步；导弹可能在这里引爆
        }  // 存活判断结束
        if ((alive_) && (moveEvent_)) {  // 引爆后 alive_ 为假，不再预约下一拍
            scheduleAt(simTime() + moveInterval_, moveEvent_);  // 安排下一周期推进
        }  // 续订移动闹钟判断结束
        return;  // 移动消息处理完毕，提前返回
    }  // moveEvent_ 分支结束
    if (msg == selfDestructEvent_) {  // 若是超时自毁闹钟（只触发一次）
        selfDestructEvent_ = nullptr;  // 即将 delete，成员先摘掉避免悬空
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;                    // 释放自毁闹钟消息
            doomedMsg = nullptr;
        }
        if ((kind_ == PlatformKind::Missile) && (alive_)) {  // 仍是导弹且在飞=没撞上目标
            SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 燃料耗尽/超时，未命中目标 "  // 打印超时未命中日志
                      << targetId_ << " 时刻=" << simTime() << "\n"  // 续写目标 ID 与仿真时刻
                      << std::flush;  // 刷新输出
            destroyShell();  // 拆掉导弹 compound 外壳
        }  // 导弹超时自毁判断结束
        return;  // 自毁消息处理完毕，提前返回
    }  // selfDestructEvent_ 分支结束
    if (msg == destroyShellEvent_) {  // 若是命中后预约在“当前时刻”拆除的消息
        destroyShellEvent_ = nullptr;  // 成员先摘掉，即将 delete
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;                    // 释放拆外壳闹钟消息
            doomedMsg = nullptr;
        }
        destroyShell();  // 调用 deleteModule 删除父外壳
        return;  // 拆外壳消息处理完毕，提前返回
    }  // destroyShellEvent_ 分支结束
    EngineInjectMessage *inj = dynamic_cast<EngineInjectMessage *>(msg);
    if (inj) {
        applyPluginData(inj);
        delete inj;
        inj = nullptr;
        return;
    }
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;  // 未知消息，释放以防内存泄漏
        doomedMsg = nullptr;
    }
}  // handleMessage 结束

/**
 * @brief 按航向推进；仅导弹在距离目标 ≤ 杀伤半径时引爆。
 * 每个移动周期调用一次，更新经纬度并检测命中
 */
void PlatformCore::advanceMotion(void) {
    GeoUtils::moveByHeading(latitude_, longitude_, headingDeg_, speedMps_,  // 按航向匀速推进一步
                            moveInterval_.dbl());  // 按航向与速度推进，经纬度就地更新

    SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 时刻=" << simTime()  // 每拍推进都打一行，便于对照雷达扫描
              << " 位置=(" << latitude_ << ", " << longitude_ << ") 航向="  // 续写经纬度
              << headingDeg_ << "度\n" << std::flush;  // 续写航向并立刻刷出

    simrecord::ManeuverFact move;                              // 这一拍的位置，回放用来画轨迹
    move.simTimeSec = simTime().dbl();
    move.platformId = platformId_;
    move.kind = (kind_ == PlatformKind::Missile) ? "missile" : "aircraft";
    move.side = (side_ == ForceSide::Blue) ? "blue" : (side_ == ForceSide::Neutral) ? "neutral" : "red";
    move.latitude = latitude_;
    move.longitude = longitude_;
    move.altitudeM = altitudeM_;
    move.headingDeg = headingDeg_;
    move.speedMps = speedMps_;
    move.alive = alive_ ? 1 : 0;
    simrecord::publishFact(move);                          // 主题 simrecord/maneuver。没绑总线时直接返回

    if ((kind_ != PlatformKind::Missile) || (targetId_.empty())) {  // 非导弹或未指定目标
        return;  // 飞机或未指定目标：只飞不撞，直接返回
    }  // 导弹且有目标才继续检测

    PlatformCore *tgt = PlatformRegistry::instance().find(targetId_);  // 在名册里查锁定的那座平台
    if ((!(tgt)) || (!(tgt->isAlive()))) {  // 目标不存在或已被摧毁
        return;  // 目标已拆或已死，等超时自毁，不再检测距离
    }  // 目标有效才继续
    const double d =  // 本弹到锁定目标的距离（公里）
        GeoUtils::distanceKm(latitude_, longitude_, tgt->latitude(), tgt->longitude());  // 计算大圆距离（公里）
    if (d <= killRadiusKm_) {  // 距离落在杀伤半径内
        detonateOn(tgt);  // 标记目标被摧毁并预约拆本弹
    }  // 命中检测结束
}  // advanceMotion 结束

/**
 * @brief 命中：标记目标被摧毁，取消本弹飞行，预约立刻拆掉导弹 compound。
 * @param target 名册里仍活着的目标 core（调用方已判空）
 * 导弹进入杀伤半径时调用
 */
void PlatformCore::detonateOn(PlatformCore *target) {
    SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 命中目标 " << target->platformId()  // 打印命中日志：本弹与目标 ID
              << " 时刻=" << simTime() << " 距离="  // 续写仿真时刻
              << GeoUtils::distanceKm(latitude_, longitude_, target->latitude(),  // 续写命中瞬间距离
                                      target->longitude())  // 续写命中瞬间距离（公里）
              << "公里\n"  // 换行结束
              << std::flush;  // 刷新输出
    simrecord::HitFact hit;                                    // 命中事实：时刻、双方、距离、位置
    hit.simTimeSec = simTime().dbl();
    hit.missileId = platformId_;
    hit.targetId = target->platformId();
    hit.shooterId = shooterId_;
    hit.distanceKm = GeoUtils::distanceKm(latitude_, longitude_, target->latitude(), target->longitude());
    hit.latitude = latitude_;
    hit.longitude = longitude_;
    simrecord::publishFact(hit);                               // 主题 simrecord/hit。外部插件记下后，回放只重发这条结果

    target->setAlive(false);  // 标记目标不再存活；雷达之后跳过它
    alive_ = false;           // 标记本弹不再推进
    if ((moveEvent_) && (moveEvent_->isScheduled())) {  // 若移动闹钟仍在 FES 中
        cancelEvent(moveEvent_);  // 取消推进；对象留给析构 cancelAndDelete
    }  // 停飞处理结束
    if ((selfDestructEvent_) && (selfDestructEvent_->isScheduled())) {  // 若超时自毁闹钟仍挂着
        cancelAndDelete(selfDestructEvent_);  // 已命中，不必再超时，取消并释放
        selfDestructEvent_ = nullptr;         // 成员指针置空
    }  // 自毁闹钟清理结束
    destroyShellEvent_ = new cMessage("destroyShellEvent");  // 创建拆外壳预约消息
    scheduleAt(simTime(), destroyShellEvent_);  // 安排在当前时刻稍后拆除，避免在 handleMessage 里删自己
}  // detonateOn 结束

/**
 * @brief 删除父 compound（仅用于动态导弹；静态飞机不要走这里）。
 *
 * deleteModule 会递归析构 core，本函数返回后对象已不存在。
 * 超时或命中后拆掉导弹外壳
 */
void PlatformCore::destroyShell(void) {
    cModule *shell = getParentModule();  // 取得 MissilePlatform 外壳模块
    if ((!(shell)) || (!(shell->getParentModule()))) {  // 没有父或已经是系统模块
        return;  // 没有父或已经是网络根，不敢删，直接返回
    }  // 可安全删除才继续
    SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 拆除动态模块 " << shell->getFullName()  // 打印拆除日志
              << "\n"  // 换行
              << std::flush;  // 刷新输出
    shell->deleteModule();  // 从 CombatScenario 上摘掉 missile_N，递归析构子模块
}  // destroyShell 结束

/**
 * @brief 导航/导引头改航向，并归一化到 [0, 360)。
 * 外部组件（如 nav）调用以更新航向
 */
void PlatformCore::setHeadingDeg(double headingDeg) {
    headingDeg_ = headingDeg;  // 先写入，可能越界
    while (headingDeg_ < 0.0) {  // 航向为负时
        headingDeg_ += 360.0;  // 加整圈归一化到 [0, 360)
    }  // 负角归一化循环结束
    while (headingDeg_ >= 360.0) {  // 航向大于等于 360 时
        headingDeg_ -= 360.0;  // 减整圈归一化到 [0, 360)
    }  // 大于等于 360 归一化循环结束
}  // setHeadingDeg 结束

/**
 * @brief 改地速（米/秒）。
 * 外部调用以更新地速
 */
void PlatformCore::setSpeedMps(double speedMps) {
    speedMps_ = speedMps;  // 写入新速度；火控发射后导弹用自己的速度，飞机一般不改
}  // setSpeedMps 结束

void PlatformCore::setLatitude(double latitude) {
    latitude_ = latitude;
}

void PlatformCore::setLongitude(double longitude) {
    longitude_ = longitude;
}

void PlatformCore::setAltitudeM(double altitudeM) {
    altitudeM_ = altitudeM;
}

/**
 * @brief 模型侧解析 injectData：按键更新成员。插件示例见 ISimulationControl::injectAt 注释。
 *
 * 数字键用 fieldAsDouble（"30" → 30.0）；文本键用 hasField + field。
 * headingDeg 覆盖航向；headingDegDelta 在当前航向上累加后再归一化。
 */
void PlatformCore::applyPluginData(const EngineInjectMessage *msg) {
    if (!(msg)) {
        return;
    }
    if ((msg->typeId() == simapi::kSteerBlobTypeId) && (msg->payloadSize() == sizeof(simapi::SteerBlob)) && (msg->payloadData())) {
        simapi::SteerBlob cmd;
        (void)std::memcpy(&cmd, msg->payloadData(), sizeof(cmd));
        setHeadingDeg(headingDeg_ + cmd.headingDegDelta);
        setSpeedMps(cmd.speedMps);
    }
    double v = 0.0;
    if (msg->fieldAsDouble("latitude", &v)) {  // 插件 fields["latitude"]="39.90"
        setLatitude(v);
    }
    if (msg->fieldAsDouble("longitude", &v)) {
        setLongitude(v);
    }
    if (msg->fieldAsDouble("altitudeM", &v)) {
        setAltitudeM(v);
    }
    if (msg->fieldAsDouble("headingDeg", &v)) {
        setHeadingDeg(v);
    }
    if (msg->fieldAsDouble("headingDegDelta", &v)) {
        setHeadingDeg(headingDeg_ + v);
    }
    if (msg->fieldAsDouble("speedMps", &v)) {
        setSpeedMps(v);
    }
    if (msg->hasField("targetId")) {
        targetId_ = msg->field("targetId");
    }
    if (msg->hasField("commandSuperior")) {
        commandSuperior_ = msg->field("commandSuperior");
    }
    if (msg->hasField("alive")) {
        const std::string a = msg->field("alive");
        setAlive(!((a == "0") || (a == "false") || (a == "False")));
    }
    SIM_INFO(simlogger::LogCategory::Model)
        << "[平台] " << platformId_ << " 收到插件数据 位置=(" << latitude_ << ", " << longitude_
        << ") 航向=" << headingDeg_ << " 速度=" << speedMps_ << " 时刻=" << simTime() << "\n"
        << std::flush;
}

/**
 * @brief 从存活变为摧毁时停机动；雷达之后会跳过本平台。
 * 命中或摧毁时由 detonateOn 等调用
 */
void PlatformCore::setAlive(bool alive) {
    if ((alive_) && (!(alive))) {  // 仅在“活→死”边沿打日志并停飞
        SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 被摧毁，时刻=" << simTime() << "\n"  // 打印被摧毁日志
                  << std::flush;  // 刷新输出
        if ((moveEvent_) && (moveEvent_->isScheduled())) {  // 若移动闹钟仍挂着
            cancelEvent(moveEvent_);  // 飞机被弹打掉后不再挪位置
        }  // 停飞处理结束
    }  // 活→死边沿处理结束
    alive_ = alive;  // 更新存活标志；允许理论上复活，本演示只用 false
}  // setAlive 结束

/**
 * @brief 把导弹挂到当前网络根下（与 commander/striker 同级）。
 * @return spawn 成功为 true
 * 火控调用以动态发射导弹
 */
bool PlatformCore::launchMissile(const MissileLaunchSpec &spec) {
    cModule *net = getSimulation()->getSystemModule();  // 取得 CombatScenario 网络根
    return DynamicSpawner::spawnMissile(spec, net) != nullptr;  // 转调 spawn；非空即成功
}  // launchMissile 结束

/**
 * @brief 在本平台外壳内按实例名找组件，如 "comm"。
 * 按 NED 实例名查找兄弟子模块
 */
cModule *PlatformCore::findComponent(const char *nedName) const {
    cModule *shell = getParentModule();  // 取得 CombatAircraft / MissilePlatform 外壳
    if ((!(shell)) || (!(nedName))) {  // 无外壳或名为空
        return nullptr;  // 无法查找，返回空指针
    }  // 参数有效才继续
    return shell->getSubmodule(nedName);  // 在外壳下按名查找；没有该名则 nullptr
}  // findComponent 结束

/**
 * @brief 仿真结束：从名册注销并打印最终位置。
 * 仿真结束时由内核调用
 */
void PlatformCore::finish(void) {
    if (registered_) {  // 若 stage0 曾登记过名册
        PlatformRegistry::instance().remove(this);  // 从名册注销，避免悬空指针
        registered_ = false;                        // 标记已注销，防止重复 remove
    }  // 名册注销结束
    SIM_INFO(simlogger::LogCategory::Model) << "[平台] " << platformId_ << " 结束 存活=" << (alive_ ? "是" : "否")  // 打印结束统计
              << " 最终位置=(" << latitude_ << ", " << longitude_ << ")\n"  // 续写最终经纬度
              << std::flush;  // 刷新输出
}  // finish 结束

}  // namespace models  // 结束 models 命名空间

