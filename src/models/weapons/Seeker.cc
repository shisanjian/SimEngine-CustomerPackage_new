/**
 * @file Seeker.cc
 * @brief 导弹导引头：周期看目标位置，在作用距离内算航向发给本弹 nav。
 *
 * 目标 ID 写在兄弟 core 的 targetId 参数上（发射时 DynamicSpawner 填好）。
 */

#include "Seeker.h"  // 包含本模块类声明，提供 Seeker 成员与接口定义

#include "platform/GeoUtils.h"          // 包含地理工具：距离与指向航向
#include "platform/PlatformCore.h"             // 包含平台身体：本弹位置、目标 ID、存活
#include "platform/PlatformRegistry.h"  // 包含平台名册：find(targetId)
#include "engine/EngineContext.h"  // 读当前 ClockMode / Wall 倍率，供丢拍教程估算一拍墙钟

#include <chrono>    // 两次寻的之间的墙钟间隔
#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush，用于导引头日志

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 Seeker 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 Seeker 注册到仿真内核，使 NED 中的 Seeker 能实例化
 */
Define_Module(Seeker);

/**
 * @brief 取消尚未触发的寻的定时。
 * 对象销毁时由 C++ 运行时调用
 */
Seeker::~Seeker(void) {
    cancelAndDelete(seekEvent_);  // 取消并释放寻的定时消息
    seekEvent_ = nullptr;         // 成员指针置空
}  // ~Seeker 结束

/**
 * @brief 读导引头半径与更新周期，预约第一次寻的。
 * 由 ComponentBase::initialize 按阶段调用
 */
void Seeker::initializeComponent(int stage) {
    if (stage == 0) {  // 第一阶段：读参并预约寻的
        seekerRangeKm_ = par("seekerRangeKm");              // 读取导引头作用距离（公里），超此距离不改航向
        seekInterval_ = par("seekInterval");                // 读取寻的更新周期
        catchUpSkip_ = par("catchUpSkip").boolValue();  // 教程：是否允许丢掉落后的周期拍
        catchUpBehindTicks_ = par("catchUpBehindTicks");  // 墙上落后达到几拍才跳（默认 2）
        if (catchUpBehindTicks_ < 2.0) {  // 至少 2 才表示“多落后了一拍”
            catchUpBehindTicks_ = 2.0;  // 1 拍只是准时到达，不能当丢拍阈值
        }  // 阈值已校正
        seekEvent_ = new cMessage("seekEvent");             // 在堆上创建寻的闹钟
        scheduleAt(simTime() + seekInterval_, seekEvent_);  // 安排一个周期后第一次寻的，出生后先飞一拍再导引
    }  // stage == 0 分支结束
    if (stage == 1) {  // 第二阶段：打印就绪信息
        PlatformCore *host = hostPlatform();  // 取得本弹平台身体
        SIM_INFO(simlogger::LogCategory::Model) << "[导引头] " << (host ? host->platformId() : "?")  // 打印导引头就绪横幅
                  << " 锁定目标=" << (host ? host->targetId() : "?")  // 续写锁定目标 ID
                  << " 作用距离=" << seekerRangeKm_ << "公里"  // 续写作用距离
                  << " 丢拍教程=" << (catchUpSkip_ ? "开" : "关")  // 标明本弹是否启用可丢拍
                  << "\n" << std::flush;  // 换行并刷新
    }  // stage == 1 分支结束
}  // initializeComponent 结束

/**
 * @brief 寻的周期到：更新航向，导弹仍存活则按可丢拍规则预约下一拍。
 *
 * 本拍仍然计算（拿到最新航向），丢掉的是“中间那些来不及算的周期”。
 * 队列里同时只有一条 seekEvent_，所以跳拍 = 把下一拍约得更远，不是从 FES 批量删除。
 * 每当有消息送达本模块时调用
 */
void Seeker::handleMessage(cMessage *msg) {
    if (msg == seekEvent_) {  // 若是寻的闹钟（复用，不 delete）
        updateGuidance();     // 算航向发给 nav（本拍保留，不丢当前这一次）
        PlatformCore *host = hostPlatform();  // 取得本弹平台身体
        if ((host) && (host->isAlive())) {  // 导弹仍存活
            scheduleAt(simTime() + nextSeekDelay(), seekEvent_);  // 可能 +1 拍，也可能 +N 拍
        }  // 续订寻的判断结束
        lastSeekWall_ = std::chrono::steady_clock::now();  // 记下本拍墙钟，供下一拍估落后
        seekWallArmed_ = true;  // 下一拍才有“上一拍”可比较
        return;  // 寻的消息处理完毕，提前返回
    }  // seekEvent_ 分支结束
    ComponentBase::handleMessage(msg);  // 其它消息交给基类处理
}  // handleMessage 结束

/**
 * @brief 教程：Wall 且墙上落后超过阈值时，下一拍跨过中间周期。
 *
 * Logical 尽快推演不跟墙钟，不丢拍。下令/发射不要抄这段。
 * 计算距下一寻的的仿真延迟
 */
simtime_t Seeker::nextSeekDelay(void) {
    if ((!(catchUpSkip_)) || (!(seekWallArmed_))) {  // 未开教程，或还没有上一拍
        return seekInterval_;  // 按 NED 周期预约
    }  // 需要估落后
    const int mode = simengine::engineClockModeNow().load();  // 当前推进模式
    if (mode != static_cast<int>(simengine::ClockMode::Wall)) {  // 非墙钟：不存在“跟丢”
        return seekInterval_;  // Logical 不跳
    }  // 仅 Wall 追赶
    double scale = simengine::engineRealtimeScaleNow().load();  // 当前倍速
    if (scale < 1e-9) {  // 防御 0
        scale = 1.0;  // 当作 1:1
    }  // 倍率有效
    const double wallElapsed =  // 上一拍 handleMessage 到现在过了多少墙钟秒
        std::chrono::duration<double>(std::chrono::steady_clock::now() - lastSeekWall_).count();
    const double oneTickWall = SIMTIME_DBL(seekInterval_) / scale;  // 一拍在该倍率下应占的墙钟
    if (oneTickWall < 1e-9) {  // 周期异常
        return seekInterval_;  // 不跳
    }  // 一拍墙钟有效
    const double behindTicks = wallElapsed / oneTickWall;  // 墙上相当于落后了几拍
    if (behindTicks + 1e-9 < catchUpBehindTicks_) {  // 还没落后到阈值（默认 2 拍）
        return seekInterval_;  // 准时或略慢，不跳
    }  // 需要追赶
    int skip = static_cast<int>(behindTicks);  // 丢掉中间拍，保留“现在这一拍已算过”
    if (skip < 2) {  // 至少跨 2 个周期才叫跳过了 1 拍
        skip = 2;  // 与阈值一致
    }  // skip>=2
    const int dropped = skip - 1;  // 中间没进队列的拍数
    skipCount_ += dropped;  // 累计，finish 时打印
    PlatformCore *host = hostPlatform();  // 日志用平台 ID
    SIM_INFO(simlogger::LogCategory::Model) << "[导引头] 教程-丢拍 " << (host ? host->platformId() : "?")  // 标明这是教程日志
              << " 墙上落后≈" << behindTicks << "拍 跳过" << dropped  // 续写落后与跳过数量
              << "拍 下一寻的 +" << (skip * SIMTIME_DBL(seekInterval_)) << "s 时刻="  // 续写下一拍延迟
              << simTime() << "\n" << std::flush;  // 当前仿真时刻
    return seekInterval_ * skip;  // 一次约到 N 个周期后，中间不 schedule
}  // nextSeekDelay 结束

/**
 * @brief 目标存活且在作用距离内则算航向，发给 nav。
 * 每个寻的周期调用一次
 */
void Seeker::updateGuidance(void) {
    PlatformCore *host = hostPlatform();  // 取得本弹平台身体
    if ((!(host)) || (!(host->isAlive()))) {  // 弹不存在或已死
        return;  // 弹已死或外壳正在拆，直接返回
    }  // 本弹存活才继续
    const std::string &tid = host->targetId();  // 取得锁定目标 ID 引用
    if (tid.empty()) {  // 发射规格漏填目标
        return;  // 无目标可跟踪，直接返回
    }  // 目标 ID 有效才继续
    PlatformCore *tgt = PlatformRegistry::instance().find(tid);  // 在名册里查目标平台
    if ((!(tgt)) || (!(tgt->isAlive()))) {  // 目标不存在或已摧毁
        if (hadLock_) {  // 曾经锁过，现在丢了才打日志
            SIM_INFO(simlogger::LogCategory::Model) << "[导引头] " << host->platformId() << " 丢失目标 " << tid  // 打印丢失目标日志
                      << " 时刻=" << simTime() << "\n"  // 续写仿真时刻
                      << std::flush;  // 刷新输出
            hadLock_ = false;  // 清除锁定标志
        }  // 丢失日志结束
        return;  // 无法制导，直接返回
    }  // 目标存活才继续

    const double d = GeoUtils::distanceKm(host->latitude(), host->longitude(),  // 本弹到目标的大圆距离
                                          tgt->latitude(), tgt->longitude());  // 计算本弹到目标的距离（公里）
    if (d > seekerRangeKm_) {  // 目标超出导引头作用距离
        SIM_INFO(simlogger::LogCategory::Model) << "[导引头] " << host->platformId() << " 目标超出作用距离 " << d  // 打印超距
                  << "公里 时刻=" << simTime() << "\n" << std::flush;  // 续写时刻并刷新
        return;  // 保持发射时的初始航向，直接返回
    }  // 在作用距离内才继续

    const double heading = GeoUtils::headingDegTo(  // 本弹当前位置指向目标的航向
        host->latitude(), host->longitude(), tgt->latitude(), tgt->longitude());  // 计算指向目标的航向（度）
    ++lockCount_;     // 给出制导的次数加一
    hadLock_ = true;  // 标记当前有锁定，用于丢失检测

    CombatMessage *g = new CombatMessage("guidance");  // 创建制导报文
    g->setKind(CK_GUIDANCE);              // 设置报文种类为制导
    g->setTargetId(tid);                  // 设置目标 ID
    g->setHeadingDeg(heading);            // 设置指令航向
    g->setDistanceKm(d);                  // 设置当前距离
    g->setLatitude(tgt->latitude());      // 设置目标纬度
    g->setLongitude(tgt->longitude());    // 设置目标经度
    sendLocal("nav", g);  // 投给导航组件，nav 把航向写进 core

    if ((lockCount_ == 1) || (lockCount_ % 10 == 0)) {  // 首次或每 10 次降频打印
        SIM_INFO(simlogger::LogCategory::Model) << "[导引头] " << host->platformId() << " 跟踪 " << tid  // 打印跟踪日志
                  << " 距离=" << d << "公里 指令航向=" << heading  // 续写距离与航向
                  << "度 时刻=" << simTime() << "\n"  // 续写时刻
                  << std::flush;  // 降频打印，避免每拍刷屏
    }  // 降频打印判断结束
}  // updateGuidance 结束

/**
 * @brief 仿真结束打印给出制导的次数。
 * 仿真结束时由内核调用
 */
void Seeker::finish(void) {
    PlatformCore *host = hostPlatform();  // 取得本弹平台身体
    SIM_INFO(simlogger::LogCategory::Model) << "[导引头] " << (host ? host->platformId() : componentId_)  // 打印结束统计
              << " 结束 锁定次数=" << lockCount_ << " 丢拍=" << skipCount_  // 续写制导次数与教程丢拍数
              << "\n" << std::flush;  // 刷新输出
}  // finish 结束

}  // namespace models  // 结束 models 命名空间

