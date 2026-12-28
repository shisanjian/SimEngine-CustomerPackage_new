/**
 * @file ComponentBase.cc
 * @brief 所有挂载组件的公共实现：找本机 core、给兄弟发报文、经电台跨平台转发。
 */

#include "ComponentBase.h"  // 包含本类声明，提供 ComponentBase 成员与接口定义

#include "PlatformCore.h"        // 包含平台身体：hostPlatform() 要转成 PlatformCore*
#include "simlogger/SimLogger.h"

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、sendDirect、par、getName 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 ComponentBase 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 ComponentBase 注册到仿真内核，使 NED 中的 ComponentBase 能实例化
 */
Define_Module(ComponentBase);

/**
 * @brief OMNeT 分阶段初始化。
 * @param stage 0=读自己的 NED 参数；0 和 1 都会再调派生类 initializeComponent
 * 仿真初始化时由内核按阶段调用
 */
void ComponentBase::initialize(int stage) {
    SIM_LOG_SCOPE(getFullPath());
    if (stage == 0) {  // 只在第一阶段读参，避免读两遍
        componentId_ = par("componentId").stdstringValue();  // 从 NED 读取 componentId 字符串；空则下面用实例名
        if (componentId_.empty()) {          // 场景没填 componentId
            componentId_ = getName();        // 用子模块实例名，如 "radar"、"comm"
        }  // componentId 补全结束
    }  // stage == 0 分支结束
    initializeComponent(stage);  // 调用派生类读 rangeKm、调度定时器等
}  // initialize 结束

/** 基类默认什么都不做；RadarSensor / FireControl 等覆盖此函数。 */
/**
 * @brief 派生类覆盖；基类空实现
 */
void ComponentBase::initializeComponent(int /*stage*/) {}

/**
 * @brief 入门默认处理。
 * @param msg CombatMessage 则交给 onCombatMessage 后 delete；其它也 delete
 *
 * 派生类的扫描/移动定时消息必须在覆盖的 handleMessage 里先拦掉，
 * 否则会走进这里被当成未知消息删掉。
 * 每当有消息送达本模块时由内核调用
 */
void ComponentBase::handleMessage(cMessage *msg) {
    SIM_LOG_SCOPE(getFullPath());
    CombatMessage *cm = dynamic_cast<CombatMessage *>(msg);  // 尝试转为作战报文；不是则为 nullptr
    if (cm) {                         // 是航迹、交战命令、制导等作战报文
        onCombatMessage(cm);          // 调用派生类处理（默认空）
        delete cm;                    // 所有权在这里结束；转发必须事先 dup
        cm = nullptr;
        return;                       // 作战报文处理完毕，提前返回
    }  // CombatMessage 分支结束
    EngineInjectMessage *inj = dynamic_cast<EngineInjectMessage *>(msg);
    if (inj) {
        onInjectData(inj);
        delete inj;
        inj = nullptr;
        return;
    }
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;  // 未知 cMessage，释放避免泄漏
        doomedMsg = nullptr;
    }
}  // handleMessage 结束

/** 默认不处理作战报文；CommRadio / FireControl / C2 / 导航覆盖。 */
/**
 * @brief 派生类覆盖；基类空实现
 */
void ComponentBase::onCombatMessage(CombatMessage * /*msg*/) {}

/**
 * @brief 默认解析：平台组件收到插件数据时，转给 core 写运动学。
 * 投到外壳或 core 时走 PlatformCore::handleMessage；投到 nav/radar 等走这里。
 */
void ComponentBase::onInjectData(EngineInjectMessage *msg) {
    PlatformCore *host = hostPlatform();
    if (host) {
        host->applyPluginData(msg);  // 与直接投到 core 同一套键
    }
}

/** 默认仿真结束无统计；雷达/火控等覆盖后打印计数。 */
/**
 * @brief 派生类覆盖；基类空实现
 */
void ComponentBase::finish(void) {}

/**
 * @brief 取本平台身体。
 * @return 父 compound 下实例名为 "core" 的 PlatformCore；找不到则 nullptr
 * 各组件取本机平台身体的公共入口
 */
PlatformCore *ComponentBase::hostPlatform(void) const {
    cModule *shell = getParentModule();  // 取得 CombatAircraft / MissilePlatform 外壳
    if (!(shell)) {                        // 尚未挂到网上（极少见）
        return nullptr;                  // 无外壳，返回空指针
    }  // 外壳有效才继续
    return dynamic_cast<PlatformCore *>(shell->getSubmodule("core"));  // 按名 "core" 查找并转为 PlatformCore*
}  // hostPlatform 结束

/**
 * @brief 按实例名找兄弟组件。
 * @param nedName 如 "fireControl"、"comm"、"nav"
 * 在同平台外壳下查找兄弟子模块
 */
cModule *ComponentBase::findSibling(const char *nedName) const {
    cModule *shell = getParentModule();  // 取得共同的父亲（平台外壳）
    if ((!(shell)) || (!(nedName))) {            // 无父模块或名为空
        return nullptr;                  // 无法查找，返回空指针
    }  // 参数有效才继续
    return shell->getSubmodule(nedName);  // 按实例名查找；没有这个名字则返回 nullptr
}  // findSibling 结束

/**
 * @brief 把报文源平台写成自己 host 的 platformId。
 * @return 同一指针，便于 sendLocal(stampSource(msg)) 这种写法
 * 发送前填上源平台 ID
 */
CombatMessage *ComponentBase::stampSource(CombatMessage *msg) const {
    if (!(msg)) {  // 空指针防御
        return nullptr;  // 无报文，返回空指针
    }  // 报文有效才继续
    PlatformCore *host = hostPlatform();  // 取得本机 core
    if (host) {  // 本机平台身体存在
        msg->setSourcePlatform(host->platformId());  // 写入源平台 ID，例如 RED-STK
    }  // 源平台写入结束
    return msg;  // 返回同一指针，便于链式调用
}  // stampSource 结束

/**
 * @brief 投到本平台另一组件的 in 门（不经电台、不算距离）。
 * @param componentName 兄弟实例名
 * @param msg 成功则所有权交给对方；失败则本函数 delete
 * 本机组件间直接投递
 */
void ComponentBase::sendLocal(const char *componentName, CombatMessage *msg) {
    if (!(msg)) {  // 空指针防御
        return;  // 无报文可发，直接返回
    }  // 报文有效才继续
    stampSource(msg);  // 填上源平台 ID
    cModule *dest = findSibling(componentName);  // 找雷达/火控/C2/导航等兄弟组件
    if ((!(dest)) || (!(dest->hasGate("in")))) {         // 没挂这个组件，或没有 in 门
        // 场景：本机投递失败（可恢复）。WARN 会进 runtime.log 和 error.log。
        SIM_WARN(simlogger::LogCategory::Model)
            << "[组件] " << componentId_ << " 无法投递到本地 " << componentName;
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;  // 发不出去必须自己释放
            doomedMsg = nullptr;
        }
        return;      // 投递失败，直接返回
    }  // 目标组件有效才继续
    sendDirect(msg, dest, "in");  // OMNeT++ 立即投递到目标 in 门，不走 NED connections
}  // sendLocal 结束

/**
 * @brief 经本平台 comm 发往其它平台。
 * @param destPlatform 宿平台 platformId；若等于自己则改走 sendLocal
 * @param componentName 对端子模块名
 * @param msg 会写入 destPlatform / destComponent
 * 跨平台经电台转发
 */
void ComponentBase::sendToPlatform(const std::string &destPlatform,  // 宿平台业务 ID
                                  const char *componentName, CombatMessage *msg) {
    if (!(msg)) {  // 空指针防御
        return;  // 无报文可发，直接返回
    }  // 报文有效才继续
    stampSource(msg);  // 填上源平台 ID
    PlatformCore *host = hostPlatform();  // 取得本机 core，用来判断是否自发自收
    if ((host) && (destPlatform == host->platformId())) {  // 宿平台其实是自己
        sendLocal(componentName, msg);  // 改走本地投递，不经电台
        return;                         // 本地投递完毕，提前返回
    }  // 自发自收分支结束
    msg->setDestPlatform(destPlatform);                           // 写入宿平台 ID，电台靠这个决定转给谁
    msg->setDestComponent(componentName ? componentName : "");    // 写入对端再投给哪个组件
    cModule *comm = findSibling("comm");                          // 在本机外壳下找电台
    if ((!(comm)) || (!(comm->hasGate("in")))) {  // 本机未挂电台或没有 in 门
        // 场景：跨平台转发失败。同样用 WARN，不要用 FATAL（仿真还可继续）。
        SIM_WARN(simlogger::LogCategory::Model)
            << "[组件] " << componentId_ << " 本平台无通信组件，无法发往 " << destPlatform;
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;  // 发不出去必须自己释放
            doomedMsg = nullptr;
        }
        return;      // 投递失败，直接返回
    }  // 电台有效才继续
    sendDirect(msg, comm, "in");  // 投给 CommRadio::onCombatMessage，由它算距离转发
}  // sendToPlatform 结束

}  // namespace models  // 结束 models 命名空间

