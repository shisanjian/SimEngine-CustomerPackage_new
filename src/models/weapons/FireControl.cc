/**
 * @file FireControl.cc
 * @brief 火控：收航迹/交战命令，校验弹舱后动态发射导弹。
 *
 * 发射规格填好后调用 host->launchMissile → DynamicSpawner。
 * 成功则减弹，并给本机 C2 发 LAUNCH_ACK（本机无 C2 则 sendLocal 失败会删报文）。
 */

#include "FireControl.h"  // 包含本模块类声明，提供 FireControl 成员与接口定义

#include "platform/GeoUtils.h"          // 包含地理工具：射手指向目标的初始航向
#include "platform/PlatformCore.h"             // 包含平台身体：host 位置、阵营、launchMissile
#include "platform/PlatformRegistry.h"  // 包含平台名册：确认目标仍活着

#include "simlogger/SimLogger.h"  // 提供统一日志
#include "simrecord/FactPublish.h"  // 发射成功时把事实发到总线
#include <sstream>   // 提供 std::ostringstream，拼导弹 platformId

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 FireControl 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 FireControl 注册到仿真内核，使 NED 中的 FireControl 能实例化
 */
Define_Module(FireControl);

/**
 * @brief 取消自动发射/命令延迟发射的定时消息。
 * 对象销毁时由 C++ 运行时调用
 */
FireControl::~FireControl(void) {
    cancelAndDelete(autoLaunchEvent_);  // 取消并释放 NED autoLaunchTime 闹钟
    autoLaunchEvent_ = nullptr;         // 成员指针置空
    cancelAndDelete(orderLaunchEvent_);  // 取消并释放收到命令后 launchDelay 闹钟
    orderLaunchEvent_ = nullptr;         // 成员指针置空
}  // ~FireControl 结束

/**
 * @brief 读弹舱与导弹规格；autoLaunchTime>=0 时不靠 C2 也会到点发射。
 * 由 ComponentBase::initialize 按阶段调用
 */
void FireControl::initializeComponent(int stage) {
    if (stage == 0) {  // 第一阶段：读参并可能预约自动发射
        magazine_ = par("magazine").intValue();                      // 读取剩余弹数
        assignedTarget_ = par("assignedTarget").stdstringValue();    // 读取预分配目标 ID，可空
        missileNedType_ = par("missileNedType").stdstringValue();    // 读取导弹 NED 类型，默认 MissilePlatform
        missileIdPrefix_ = par("missileIdPrefix").stdstringValue();  // 读取导弹 ID 前缀，如 MSL-STK-
        missileSpeedMps_ = par("missileSpeedMps");                   // 读取弹速（米/秒）
        missileKillRadiusKm_ = par("missileKillRadiusKm");           // 读取杀伤半径（公里）
        missileMaxFlightSec_ = par("missileMaxFlightTime").doubleValue();  // 读取超时秒数
        autoLaunchTime_ = par("autoLaunchTime");  // 读取自动发射时刻；<0 表示只听 C2
        launchDelay_ = par("launchDelay");        // 读取收到命令后再等的时间

        if (autoLaunchTime_ >= SIMTIME_ZERO) {  // 若配置了非负自动发射时刻
            autoLaunchEvent_ = new cMessage("autoLaunchEvent");  // 创建自动发射闹钟
            scheduleAt(autoLaunchTime_, autoLaunchEvent_);  // 安排到绝对仿真时刻触发
        }  // 自动发射定时设置结束
    }  // stage == 0 分支结束
    if (stage == 1) {  // 第二阶段：打印就绪信息
        PlatformCore *host = hostPlatform();  // 取得本机平台身体
        SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << (host ? host->platformId() : "?")  // 打印火控就绪横幅
                  << " 就绪 弹量=" << magazine_ << " 预分配目标="  // 续写弹量
                  << (assignedTarget_.empty() ? "无（等待C2命令）" : assignedTarget_)  // 续写预分配目标或提示
                  << "\n"  // 换行
                  << std::flush;  // 刷新输出
    }  // stage == 1 分支结束
}  // initializeComponent 结束

/**
 * @brief 自动发射或命令延迟到期后调用 tryLaunch。
 * 每当有消息送达本模块时调用
 */
void FireControl::handleMessage(cMessage *msg) {
    if ((msg == autoLaunchEvent_) || (msg == orderLaunchEvent_)) {  // 两种闹钟都是“该发射了”
        if (msg == autoLaunchEvent_) {  // 若是自动发射闹钟
            autoLaunchEvent_ = nullptr;  // 一次性闹钟，成员先摘掉
        } else {  // 若是命令延迟发射闹钟
            orderLaunchEvent_ = nullptr;  // 一次性闹钟，成员先摘掉
        }  // 闹钟类型分支结束
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;     // 释放闹钟消息
            doomedMsg = nullptr;
        }
        tryLaunch();    // 校验弹舱/目标后 spawn 导弹
        return;         // 发射处理完毕，提前返回
    }  // 发射闹钟分支结束
    ComponentBase::handleMessage(msg);  // 其它消息交给基类；CombatMessage 进 onCombatMessage
}  // handleMessage 结束

/**
 * @brief 航迹可补目标；交战命令则预约 launchDelay 后发射。
 * 基类收到作战报文后调用
 */
void FireControl::onCombatMessage(CombatMessage *msg) {
    if (!(msg)) {  // 空指针防御
        return;  // 无报文可处理，直接返回
    }  // 报文有效才继续
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    if ((!(host)) || (!(host->isAlive()))) {  // 本机不存在或已死
        return;  // 本机已死不再接弹，直接返回
    }  // 本机存活才继续

    if (msg->getKind() == CK_TRACK_REPORT) {  // 若是雷达发来的航迹报告
        SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << host->platformId() << " 收到航迹 目标=" << msg->targetId()  // 打印航迹
                  << " 距离=" << msg->distanceKm() << "公里 时刻=" << simTime() << "\n"  // 续写距离与时刻
                  << std::flush;  // 刷新输出
        if (assignedTarget_.empty()) {  // 若尚未有预分配目标
            assignedTarget_ = msg->targetId();  // 用雷达第一份航迹补目标 ID
        }  // 目标补全结束
        return;  // 航迹处理完毕，提前返回
    }  // CK_TRACK_REPORT 分支结束

    if (msg->getKind() == CK_ENGAGE_ORDER) {  // 若是 C2 发来的交战命令
        if (!(msg->targetId().empty())) {  // 命令里指定了目标
            assignedTarget_ = msg->targetId();  // 命令指定的目标覆盖原值
        }  // 目标覆盖结束
        SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << host->platformId() << " 收到交战命令 来自="  // 打印收到交战命令日志
                  << msg->sourcePlatform() << " 目标=" << assignedTarget_  // 续写来源平台与目标
                  << " 时刻=" << simTime() << "\n"  // 续写仿真时刻
                  << std::flush;  // 刷新输出
        if ((orderLaunchEvent_) && (orderLaunchEvent_->isScheduled())) {  // 已经约了发射
            return;  // 不重复 schedule，直接返回
        }  // 重复预约判断结束
        orderLaunchEvent_ = new cMessage("orderLaunchEvent");  // 创建命令延迟发射闹钟
        simtime_t when = simTime() + (launchDelay_ > SIMTIME_ZERO ? launchDelay_ : SIMTIME_ZERO);  // 计算发射时刻
        scheduleAt(when, orderLaunchEvent_);  // 安排发射；delay=0 则本时刻稍后立刻发射
    }  // CK_ENGAGE_ORDER 分支结束
}  // onCombatMessage 结束

/**
 * @brief 弹舱、目标存活校验后组发射规格并 spawn；成功则减弹并通知 C2。
 * 自动或命令延迟到期时调用
 */
void FireControl::tryLaunch(void) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    if ((!(host)) || (!(host->isAlive()))) {  // 射手不存在或已死
        return;  // 无法发射，直接返回
    }  // 射手存活才继续
    if (magazine_ <= 0) {  // 弹舱已空
        SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << host->platformId() << " 弹舱为空，无法发射\n"  // 打印弹舱空日志
                  << std::flush;  // 刷新输出
        return;  // 无法发射，直接返回
    }  // 弹量检查结束
    if (assignedTarget_.empty()) {  // 尚无交战目标
        SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << host->platformId() << " 无交战目标，取消发射\n"  // 打印无目标日志
                  << std::flush;  // 刷新输出
        return;  // 无法发射，直接返回
    }  // 目标 ID 检查结束
    PlatformCore *tgt = PlatformRegistry::instance().find(assignedTarget_);  // 在名册里查目标平台
    if ((!(tgt)) || (!(tgt->isAlive()))) {  // 目标不存在或已摧毁
        SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << host->platformId() << " 目标 " << assignedTarget_  // 打印目标无效日志
                  << " 不存在或已摧毁\n"  // 续写原因
                  << std::flush;  // 刷新输出
        return;  // 无法发射，直接返回
    }  // 目标存活检查结束

    const double heading = GeoUtils::headingDegTo(  // 射手当前位置指向目标的航向
        host->latitude(), host->longitude(), tgt->latitude(), tgt->longitude());  // 计算初始指向目标的航向（度）

    ++launched_;  // 本机已发射枚数加一（用于 ID 后缀）
    std::ostringstream id;  // 声明字符串流，拼导弹 platformId
    if (!(missileIdPrefix_.empty())) {  // 若场景指定了 ID 前缀
        id << missileIdPrefix_;  // 写入前缀，如 MSL-STK-
    } else {  // 未指定前缀
        id << "MSL-" << host->platformId() << "-";  // 默认带射手 ID 的前缀
    }  // ID 前缀分支结束
    id << launched_;  // 追加发射序号，最终如 MSL-STK-1

    MissileLaunchSpec spec;  // 声明发射规格结构，交给 DynamicSpawner 写 NED 参数
        spec.nedType = missileNedType_.empty() ? "simengine.platform.MissilePlatform" : missileNedType_;
    spec.platformId = id.str();  // 填导弹业务 ID
    spec.side = (host->side() == ForceSide::Blue) ? "blue" : "red";  // 填阵营，与射手同色
    spec.shooterId = host->platformId();  // 填射手 ID
    spec.targetId = assignedTarget_;      // 填锁定目标 ID
    spec.commandSuperior = host->platformId();  // 填上级 ID=射手，便于日志
    spec.latitude = host->latitude();           // 填出生在射手当前纬度
    spec.longitude = host->longitude();         // 填出生在射手当前经度
    spec.altitudeM = host->altitudeM();         // 填出生高度
    spec.headingDeg = heading;                  // 填初始航向
    spec.speedMps = missileSpeedMps_;           // 填导弹地速
    spec.moveIntervalSec = 0.2;                 // 填推进周期；导弹比飞机更密
    spec.killRadiusKm = missileKillRadiusKm_;   // 填杀伤半径
    spec.maxFlightTimeSec = missileMaxFlightSec_;  // 填超时秒数

    SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << host->platformId() << " 时刻=" << simTime()  // 打印发射日志
              << " 发射导弹 " << spec.platformId << " → " << spec.targetId  // 续写导弹 ID 与目标
              << " 初始航向=" << heading << "度\n"  // 续写初始航向
              << std::flush;  // 刷新输出

    if (host->launchMissile(spec)) {  // 转调 spawn，成功则非空
        --magazine_;  // spawn 成功才扣弹
        simrecord::LaunchFact fired;               // 只有发射成功才记录
        fired.simTimeSec = simTime().dbl();
        fired.shooterId = host->platformId();
        fired.missileId = spec.platformId;
        fired.targetId = spec.targetId;
        fired.latitude = spec.latitude;
        fired.longitude = spec.longitude;
        fired.headingDeg = spec.headingDeg;
        simrecord::publishFact(fired);            // 主题 simrecord/launch。回放不会因此再创建导弹
        CombatMessage *ack = new CombatMessage("launchAck");  // 创建发射回执报文
        ack->setKind(CK_LAUNCH_ACK);              // 设置报文种类为发射确认
        ack->setTargetId(spec.platformId);        // 借用 targetId 字段填导弹 ID
        ack->setText(spec.targetId);                // 文本里记下交战目标 ID
        sendLocal("c2", ack);                       // 投给本机 C2；若无 c2，sendLocal 会删报文并打日志
    }  // 发射成功分支结束
}  // tryLaunch 结束

/**
 * @brief 仿真结束打印已发射数与余弹。
 * 仿真结束时由内核调用
 */
void FireControl::finish(void) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    SIM_INFO(simlogger::LogCategory::Model) << "[火控] " << (host ? host->platformId() : componentId_)  // 打印结束统计
              << " 结束 已发射=" << launched_ << " 余弹=" << magazine_ << "\n"  // 续写已发射数与余弹
              << std::flush;  // 刷新输出
}  // finish 结束

}  // namespace models  // 结束 models 命名空间

