/**
 * @file CommandControl.cc
 * @brief 指挥控制：到点向下属火控发 ENGAGE_ORDER，并收航迹/发射回执。
 *
 * 下属 ID 优先用 NED orderSubordinate；空则取名册里第一个 subordinatesOf。
 */

#include "CommandControl.h"  // 包含本模块类声明，提供 CommandControl 成员与接口定义

#include "PlatformCore.h"             // 包含平台身体：host 存活、platformId
#include "platform/PlatformRegistry.h"  // 包含平台名册：下属列表

#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush，用于 C2 日志

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 CommandControl 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 CommandControl 注册到仿真内核，使 NED 中的 CommandControl 能实例化
 */
Define_Module(CommandControl);

/**
 * @brief 取消尚未触发的下令定时。
 * 对象销毁时由 C++ 运行时调用
 */
CommandControl::~CommandControl(void) {
    cancelAndDelete(orderEvent_);  // 取消并释放 issueOrderTime 闹钟
    orderEvent_ = nullptr;         // 成员指针置空
}  // ~CommandControl 结束

/**
 * @brief 读下令对象与时刻；issueOrderTime>=0 才调度。
 * 由 ComponentBase::initialize 按阶段调用
 */
void CommandControl::initializeComponent(int stage) {
    if (stage == 0) {  // 第一阶段：读参并可能预约下令
        orderSubordinate_ = par("orderSubordinate").stdstringValue();  // 读取下属 ID，如 RED-STK
        orderTarget_ = par("orderTarget").stdstringValue();            // 读取攻击目标 ID，如 BLUE-TGT
        issueOrderTime_ = par("issueOrderTime");                       // 读取绝对仿真下令时刻
        if (issueOrderTime_ >= SIMTIME_ZERO) {  // 若配置了非负下令时刻
            orderEvent_ = new cMessage("orderEvent");  // 创建下令闹钟
            scheduleAt(issueOrderTime_, orderEvent_);  // 安排到绝对时刻；<0 表示本机 C2 不下令（突击机）
        }  // 下令定时设置结束
    }  // stage == 0 分支结束
    if (stage == 1) {  // 第二阶段：打印计划信息
        PlatformCore *host = hostPlatform();  // 取得本机平台身体
        if (issueOrderTime_ >= SIMTIME_ZERO) {  // 若本机 C2 会下令
            SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << (host ? host->platformId() : "?")  // 打印 C2 计划下令日志
                      << " 将在 t=" << issueOrderTime_ << "秒 命令 "  // 续写下令时刻
                      << orderSubordinate_ << " 攻击 " << orderTarget_ << "\n"  // 续写下属与目标
                      << std::flush;  // 刷新输出
        }  // 有计划下令才打印
    }  // stage == 1 分支结束
}  // initializeComponent 结束

/**
 * @brief 下令闹钟到点则 issueEngageOrder。
 * 每当有消息送达本模块时调用
 */
void CommandControl::handleMessage(cMessage *msg) {
    if (msg == orderEvent_) {  // 若是下令闹钟
        orderEvent_ = nullptr;  // 一次性闹钟，成员先摘掉
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;             // 释放闹钟消息
            doomedMsg = nullptr;
        }
        issueEngageOrder();     // 组报文经电台发给下属火控
        return;                 // 下令处理完毕，提前返回
    }  // orderEvent_ 分支结束
    ComponentBase::handleMessage(msg);  // 其它消息交给基类；航迹、回执走 onCombatMessage
}  // handleMessage 结束

/**
 * @brief 下级航迹写入统计，可补 orderTarget；发射回执只打日志。
 * 基类收到作战报文后调用
 */
void CommandControl::onCombatMessage(CombatMessage *msg) {
    if (!(msg)) {  // 空指针防御
        return;  // 无报文可处理，直接返回
    }  // 报文有效才继续
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    if (msg->getKind() == CK_TRACK_REPORT) {  // 若是下级上报的航迹
        ++tracksHeard_;  // 收到航迹条数统计加一
        SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << (host ? host->platformId() : "?") << " 收到下级航迹 来自="  // 打印收到航迹日志
                  << msg->sourcePlatform() << " 目标=" << msg->targetId()  // 续写来源平台与目标
                  << " 距离=" << msg->distanceKm() << "公里 时刻=" << simTime() << "\n"  // 续写距离与时刻
                  << std::flush;  // 刷新输出
        if (orderTarget_.empty()) {  // 场景没填攻击目标
            orderTarget_ = msg->targetId();  // 用雷达报来的目标 ID 补全
        }  // 目标补全结束
        return;  // 航迹处理完毕，提前返回
    }  // CK_TRACK_REPORT 分支结束
    if (msg->getKind() == CK_LAUNCH_ACK) {  // 若是下级火控的发射回执
        SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << (host ? host->platformId() : "?") << " 得知已发射 "  // 打印发射回执日志
                  << msg->targetId() << "\n"  // 续写导弹 ID（targetId 字段里是导弹 ID）
                  << std::flush;  // 刷新输出
    }  // CK_LAUNCH_ACK 分支结束
}  // onCombatMessage 结束

/**
 * @brief 向指定下属（或注册表里第一个下属）发送交战命令。
 * 下令闹钟到点或外部调用时执行
 */
void CommandControl::issueEngageOrder(void) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    if ((!(host)) || (!(host->isAlive()))) {  // 指挥机不存在或已死
        return;  // 无法下令，直接返回
    }  // 指挥机存活才继续

    std::string dest = orderSubordinate_;  // 先取 NED 指定的突击机 ID
    if (dest.empty()) {  // 若 NED 未指定下属
        std::vector<PlatformCore *> subs =  // 名册里把本机当上级的那些平台
            PlatformRegistry::instance().subordinatesOf(host->platformId());  // 查 commandSuperior==我的平台
        if (!(subs.empty())) {  // 若存在至少一名下属
            dest = subs.front()->platformId();  // 取字典序第一个下属的 ID
        }  // 取第一个下属结束
    }  // 下属 ID 解析结束
    if (dest.empty()) {  // 仍无下属可命令
        SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << host->platformId() << " 没有下属，无法下达交战命令\n"  // 打印无下属日志
                  << std::flush;  // 刷新输出
        return;  // 无法下令，直接返回
    }  // 下属检查结束
    if (orderTarget_.empty()) {  // 尚无攻击目标
        SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << host->platformId() << " 尚无目标，推迟命令\n"  // 打印无目标日志
                  << std::flush;  // 刷新输出
        return;  // 本演示不自动改约；需雷达先报到才有目标
    }  // 目标检查结束

    CombatMessage *order = new CombatMessage("engageOrder");  // 创建交战命令报文
    order->setKind(CK_ENGAGE_ORDER);           // 设置报文种类为交战命令
    order->setTargetId(orderTarget_);          // 设置攻击目标 ID
    order->setText("ENGAGE");                  // 设置命令文本
    order->setDestComponent("fireControl");    // 指定对端投递到 fireControl 组件
    sendToPlatform(dest, "fireControl", order);  // 经本机 comm → 下属 comm → 火控
    ++ordersIssued_;  // 已发命令数统计加一

    SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << host->platformId() << " 时刻=" << simTime() << " 命令 "  // 打印下令成功日志
              << dest << " 攻击 " << orderTarget_ << "\n"  // 续写下属与目标
              << std::flush;  // 刷新输出
}  // issueEngageOrder 结束

/**
 * @brief 仿真结束打印航迹条数与已发命令数。
 * 仿真结束时由内核调用
 */
void CommandControl::finish(void) {
    PlatformCore *host = hostPlatform();  // 取得本机平台身体
    SIM_INFO(simlogger::LogCategory::Model) << "[C2] " << (host ? host->platformId() : componentId_)  // 打印结束统计
              << " 结束 收到航迹=" << tracksHeard_ << " 已发命令=" << ordersIssued_  // 续写航迹条数与命令数
              << "\n"  // 换行
              << std::flush;  // 刷新输出
}  // finish 结束

}  // namespace models  // 结束 models 命名空间

