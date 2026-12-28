/**
 * @file TutorialModule.cc
 * @brief 教学示例：读 NED/XML 参数、周期节拍、经 out 门发包；Sink 收包。
 *
 * 与作战模型无关，用来演示 par()、xml()、xmldoc()、send()。
 */

#include "TutorialModule.h"  // 包含 TutorialModule / TutorialSink 类声明

#include "simlogger/SimLogger.h"  // 统一日志：SIM_INFO / SIM_DEBUG / SIM_WARN / SIM_ERROR

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、cXMLElement、simTime 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的教学模块定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 TutorialModule 注册到仿真内核，使 NED 能实例化
 */
Define_Module(TutorialModule);
/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 TutorialSink 注册到仿真内核，使 NED 能实例化
 */
Define_Module(TutorialSink);

namespace {  // 匿名命名空间：本文件内 XML 辅助函数，不对外暴露

/**
 * @brief 安全取 XML 属性；节点或属性不存在则返回空串。
 * 读取 XML 节点属性，缺失时返回空串而非 nullptr
 */
const char *attrOrEmpty(cXMLElement *node, const char *name) {
    if (!(node)) {  // 若节点指针为空
        return "";  // 没有节点，返回空串
    }  // 节点存在，继续读取属性
    const char *v = node->getAttribute(name);  // 取指定属性；属性不存在则为 nullptr
    return v ? v : "";  // 属性存在则返回其值，否则返回空串
}  // attrOrEmpty 结束

/**
 * @brief 取指定标签子节点的文本；不存在则返回空串。
 * 读取子节点文本内容，缺失时返回空串
 */
const char *childTextOrEmpty(cXMLElement *parent, const char *tag) {
    if (!(parent)) {  // 若父节点指针为空
        return "";  // 没有父节点，返回空串
    }  // 父节点存在，继续查找子节点
    cXMLElement *child = parent->getFirstChildWithTag(tag);  // 取第一个同名标签子节点
    if (!(child)) {  // 若找不到指定标签的子节点
        return "";  // 子节点不存在，返回空串
    }  // 子节点存在，继续读取文本
    const char *v = child->getNodeValue();  // 取子节点文本内容
    return v ? v : "";  // 文本存在则返回，否则返回空串
}  // childTextOrEmpty 结束

/**
 * @brief 取指定标签子节点的某个属性（如 unit）。
 * 读取子节点上的指定属性
 */
const char *childAttrOrEmpty(cXMLElement *parent, const char *tag, const char *attr) {
    if (!(parent)) {  // 若父节点指针为空
        return "";  // 没有父节点，返回空串
    }  // 父节点存在，继续查找子节点
    cXMLElement *child = parent->getFirstChildWithTag(tag);  // 取第一个同名标签子节点
    return attrOrEmpty(child, attr);  // 委托 attrOrEmpty 读取属性；子节点为空时也返回空串
}  // childAttrOrEmpty 结束

/**
 * @brief 打印内联 xml()：示例参数以属性形式存放。
 * 把 NED xml() 内联配置的各属性打印到控制台
 */
void dumpExtraConfigAttributes(cXMLElement *cfg) {
    if (!(cfg)) {  // 若 XML 节点为空
        SIM_INFO(simlogger::LogCategory::Model) << "  extraConfig(xml)：空\n";  // 打印空配置提示
        return;  // 无内容可打印，提前返回
    }  // 配置节点存在，逐字段打印
    SIM_INFO(simlogger::LogCategory::Model) << "  ---- extraConfig(xml 内联，属性形式) 标签=" << cfg->getTagName() << " ----\n"  // 打印配置块标题与根标签名
              << "    moduleName      = " << attrOrEmpty(cfg, "moduleName") << "\n"       // 打印 moduleName 字段
              << "    enableVerbose   = " << attrOrEmpty(cfg, "enableVerbose") << "\n"    // 打印 enableVerbose 字段
              << "    maxTicks        = " << attrOrEmpty(cfg, "maxTicks") << "\n"         // 打印 maxTicks 字段
              << "    gain            = " << attrOrEmpty(cfg, "gain") << "\n"             // 打印 gain 字段
              << "    tickInterval    = " << attrOrEmpty(cfg, "tickInterval")              // 打印 tickInterval 数值
              << " " << attrOrEmpty(cfg, "tickIntervalUnit") << "\n"                       // 打印 tickInterval 单位
              << "    distance        = " << attrOrEmpty(cfg, "distance")                  // 打印 distance 数值
              << " " << attrOrEmpty(cfg, "distanceUnit") << "\n"                           // 打印 distance 单位
              << "    noise           = " << attrOrEmpty(cfg, "noise") << "\n"             // 打印 noise 字段
              << "    lessonId        = " << attrOrEmpty(cfg, "lessonId") << "\n"          // 打印 lessonId 字段
              << "    doubleMaxTicks  = " << attrOrEmpty(cfg, "doubleMaxTicks") << "\n"    // 打印 doubleMaxTicks 字段
              << "    sinkName        = " << attrOrEmpty(cfg, "sinkName") << "\n";         // 打印 sinkName 字段
}  // dumpExtraConfigAttributes 结束

/**
 * @brief 打印 xmldoc()：示例参数以子节点形式存放。
 * 把 NED xmldoc() 文件配置的各子节点打印到控制台
 */
void dumpFileConfigChildren(cXMLElement *root) {
    if (!(root)) {  // 若 XML 根节点为空
        SIM_INFO(simlogger::LogCategory::Model) << "  fileConfig(xmldoc)：空\n";  // 打印空配置提示
        return;  // 无内容可打印，提前返回
    }  // 根节点存在，逐字段打印
    SIM_INFO(simlogger::LogCategory::Model) << "  ---- fileConfig(xmldoc，子节点形式) 根标签=" << root->getTagName() << " ----\n"  // 打印配置块标题与根标签名
              << "    moduleName      = " << childTextOrEmpty(root, "moduleName") << "\n"       // 打印 moduleName 字段
              << "    enableVerbose   = " << childTextOrEmpty(root, "enableVerbose") << "\n"    // 打印 enableVerbose 字段
              << "    maxTicks        = " << childTextOrEmpty(root, "maxTicks") << "\n"         // 打印 maxTicks 字段
              << "    gain            = " << childTextOrEmpty(root, "gain") << "\n"             // 打印 gain 字段
              << "    tickInterval    = " << childTextOrEmpty(root, "tickInterval")              // 打印 tickInterval 数值
              << " " << childAttrOrEmpty(root, "tickInterval", "unit") << "\n"                   // 打印 tickInterval 单位
              << "    distance        = " << childTextOrEmpty(root, "distance")                  // 打印 distance 数值
              << " " << childAttrOrEmpty(root, "distance", "unit") << "\n"                       // 打印 distance 单位
              << "    noise           = " << childTextOrEmpty(root, "noise") << "\n"             // 打印 noise 字段
              << "    lessonId        = " << childTextOrEmpty(root, "lessonId") << "\n"          // 打印 lessonId 字段
              << "    doubleMaxTicks  = " << childTextOrEmpty(root, "doubleMaxTicks") << "\n"    // 打印 doubleMaxTicks 字段
              << "    sinkName        = " << childTextOrEmpty(root, "sinkName") << "\n"          // 打印 sinkName 字段
              << "    note            = " << childTextOrEmpty(root, "note") << "\n";             // 打印 note 字段
}  // dumpFileConfigChildren 结束

/**
 * @brief 模型侧常用日志写法（initialize 调一次，写入 config/logs）。
 *
 * 日常只需这几步：先 SIM_LOG_SCOPE 绑定模块名，再用 SIM_INFO / SIM_DEBUG / SIM_WARN / SIM_ERROR。
 * 只包含 simlogger/SimLogger.h，后台线程写文件，不用自己管线程。
 */
void logModelApiShowcase(const std::string &fullPath, const std::string &moduleName) {
    // 本函数内后续日志自动带上 module=全路径（对应 NED 里看到的名字）
    SIM_LOG_SCOPE(fullPath);

    // 正常信息：初始化完成、关键步骤。可直接 << 变量。
    SIM_INFO(simlogger::LogCategory::Model)
        << "[日志示例] 模块已初始化 name=" << moduleName << " path=" << fullPath;

    // 调试细节：读参、内部状态。发布时把 MODEL 调到 INFO 即可关掉。
    SIM_DEBUG(simlogger::LogCategory::Model)
        << "[日志示例] 调试信息（内部状态）";

    // 可恢复问题：缺参数、投递失败等。同时写入 runtime.log 和 error.log。
    SIM_WARN(simlogger::LogCategory::Model)
        << "[日志示例] 警告（示例，不是真故障）";

    // 失败但仍继续跑：找不到对端、初始化失败等。
    SIM_ERROR(simlogger::LogCategory::Model)
        << "[日志示例] 错误（示例，不是真故障）";
}

}  // namespace  // 匿名命名空间结束

/**
 * @brief 读取 NED/XML 参数并调度首个节拍事件。
 *
 * 统一入口：par("参数名")。xmlValue() 走 MinimalEnv 的 XML 缓存。
 * 仿真开始时由内核调用一次，完成参数读取与首次节拍调度
 */
void TutorialModule::initialize(void) {
    SIM_LOG_SCOPE(getFullPath());  // 本函数内日志自动带上本模块全路径，便于对照 NED
    moduleName_ = par("moduleName").stdstringValue();      // 读取打印用模块名称
    enableVerbose_ = par("enableVerbose").boolValue();     // 读取是否每拍输出 cout 日志
    maxTicks_ = par("maxTicks").intValue();                // 读取最多执行拍数
    lessonId_ = par("lessonId").intValue();                // 读取课程号，写入发出报文的 kind
    gain_ = par("gain").doubleValue();                     // 读取分数系数
    distanceM_ = par("distance").doubleValue();            // 读取距离参数，仅演示带单位的 double
    tickInterval_ = par("tickInterval");                   // 读取节拍间隔（仿真秒）

    const int doubleMaxTicks = par("doubleMaxTicks").intValue();  // 读取 XML 里另一份 maxTicks，只打印不用于逻辑
    cXMLElement *extraConfig = par("extraConfig").xmlValue();     // 读取 NED xml() 内联配置节点
    cXMLElement *fileConfig = par("fileConfig").xmlValue();       // 读取 NED xmldoc() 文件配置根节点

    SIM_INFO(simlogger::LogCategory::Model) << "[教学模块] 初始化（NED 参数）\n"  // 打印初始化横幅
              << "  全名       = " << getFullPath() << "\n"           // 打印模块全路径
              << "  moduleName = " << moduleName_ << "\n"              // 打印 moduleName
              << "  lessonId   = " << lessonId_ << "\n"                  // 打印 lessonId
              << "  maxTicks   = " << maxTicks_                          // 打印 maxTicks
              << "（doubleMaxTicks=" << doubleMaxTicks << "）\n"        // 续写 doubleMaxTicks 对照值
              << "  gain       = " << gain_ << "\n"                      // 打印 gain
              << "  distance   = " << distanceM_ << " 米\n"             // 打印 distance
              << "  tickInterval = " << tickInterval_ << " 秒\n"        // 打印 tickInterval
              << "  enableVerbose = " << (enableVerbose_ ? "是" : "否") << "\n";  // 打印 enableVerbose 开关

    dumpExtraConfigAttributes(extraConfig);  // 打印 xml() 内联配置（属性写法）
    dumpFileConfigChildren(fileConfig);      // 打印 xmldoc() 文件配置（子节点写法）

    logModelApiShowcase(getFullPath(), moduleName_);  // 常用日志写法示例，见 config/logs

    tickEvent_ = new cMessage("tickEvent");                 // 在堆上创建节拍闹钟消息
    scheduleAt(simTime() + tickInterval_, tickEvent_);      // 安排第一拍在当前时刻加一个间隔后触发
}  // initialize 结束

/**
 * @brief 区分节拍事件与外来消息并分别处理。
 * 每当有消息送达本模块时由内核调用
 */
void TutorialModule::handleMessage(cMessage *msg) {
    SIM_LOG_SCOPE(getFullPath());  // 事件处理线程绑定模块名，日志里能对上 eventId
    if (msg == tickEvent_) {  // 若到达的是本模块自己的节拍定时消息
        doTick();  // 执行一拍：计算、发包、按需再调度；不 delete tickEvent_
        return;    // 节拍处理完毕，提前返回
    }  // 非节拍消息，按外来消息处理

    if (enableVerbose_) {  // 若开启了详细日志
        SIM_INFO(simlogger::LogCategory::Model) << "[教学模块] " << moduleName_ << " 收到外来消息 name="  // 打印模块名与外来消息名
                  << msg->getName() << " 时刻=" << simTime() << "\n"        // 续写消息名与到达时刻
                  << std::flush;  // 立即刷新输出缓冲区
    }  // 未开启详细日志则静默接收
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;  // 外来消息所有权在这里结束，必须释放
        doomedMsg = nullptr;
    }
}  // handleMessage 结束

/**
 * @brief 执行一拍：计算分数、经 out 门发送并按需再调度。
 * 一次完整节拍：计分、发包、决定是否预约下一拍
 */
void TutorialModule::doTick(void) {
    ++tickCount_;  // 已执行拍数加一

    const double noiseNow = par("noise").doubleValue();  // 每拍重读 noise 参数，便于以后改 volatile
    const double score = gain_ * (1.0 + noiseNow);       // 按增益与噪声计算演示用分数

    if (enableVerbose_) {  // 若开启了详细日志
        SIM_INFO(simlogger::LogCategory::Model) << "[教学模块] " << moduleName_                          // 打印模块名
                  << " 第 " << tickCount_ << "/" << maxTicks_ << " 拍"    // 打印当前拍数与上限
                  << " 时刻=" << simTime()                                 // 打印当前仿真时刻
                  << " noise=" << noiseNow                                // 打印本拍噪声值
                  << " score=" << score                                   // 打印本拍分数
                  << " distance=" << distanceM_ << "米\n"                  // 打印距离参数
                  << std::flush;  // 立即刷新输出缓冲区
    }  // 未开启详细日志则静默执行
    EV << "[教学模块] tick=" << tickCount_ << " score=" << score << "\n";  // 向 OMNeT++ 事件日志输出节拍信息

    cMessage *payload = new cMessage("lessonPacket");  // 在堆上创建待发报文
    payload->setKind(lessonId_);                       // 用 kind 字段携带课程号
    payload->setTimestamp(simTime());                  // 记录发送时刻到报文时间戳
    (void)send(payload, "out");                              // 经 NED connections 定义的 out 门发送到 sink.in

    if (tickCount_ < maxTicks_) {  // 若尚未达到最大拍数
        scheduleAt(simTime() + tickInterval_, tickEvent_);  // 预约下一拍，形成周期循环
    } else if (enableVerbose_) {  // 已达上限且开启详细日志
        SIM_INFO(simlogger::LogCategory::Model) << "[教学模块] " << moduleName_ << " 已达 maxTicks，停止节拍调度\n"  // 打印停止调度提示
                  << std::flush;  // 立即刷新输出缓冲区
    } else {
        /* 其余情况保持原处理 */
    }  // 已达上限且未开启详细日志则静默停止
}  // doTick 结束

/**
 * @brief 打印统计并取消删除节拍定时消息。
 * 仿真结束时由内核调用，用于汇总本模块统计
 */
void TutorialModule::finish(void) {
    SIM_INFO(simlogger::LogCategory::Model) << "[教学模块] " << moduleName_ << " 结束：共执行 "  // 打印模块名
              << tickCount_ << " 拍，lessonId=" << lessonId_ << "\n"  // 续写总拍数与课程号
              << std::flush;  // 立即刷新输出缓冲区

    if (tickEvent_) {  // 若节拍定时消息仍存在（可能仍挂在未来事件集 FES 中）
        cancelAndDelete(tickEvent_);  // 取消调度并释放消息，防止泄漏
        tickEvent_ = nullptr;         // 指针置空，避免悬空引用
    }  // 无定时消息则无需清理
}  // finish 结束

/**
 * @brief 读取接收端名称并打印初始化信息。
 * 仿真开始时由内核调用一次，读取参数并打印初始化信息
 */
void TutorialSink::initialize(void) {
    sinkName_ = par("sinkName").stdstringValue();  // 读取打印用接收端名称
    SIM_INFO(simlogger::LogCategory::Model) << "[教学接收端] 初始化 name=" << sinkName_  // 打印接收端名称
              << " 全名=" << getFullPath() << "\n"          // 续写模块全路径
              << std::flush;  // 立即刷新输出缓冲区
}  // initialize 结束

/**
 * @brief 累计接收计数后释放消息所有权。
 * 每当有消息送达接收端时由内核调用
 */
void TutorialSink::handleMessage(cMessage *msg) {
    ++received_;  // 累计接收条数加一

    SIM_INFO(simlogger::LogCategory::Model) << "[教学接收端] " << sinkName_                    // 打印接收端名称
              << " 收到第 " << received_ << " 条"                 // 打印累计条数
              << " name=" << msg->getName()                       // 打印报文名称
              << " kind(lessonId)=" << msg->getKind()             // 打印 kind（课程号）
              << " 发送时间戳=" << msg->getTimestamp()             // 打印发送时刻
              << " 到达时刻=" << simTime() << "\n"                // 打印到达时刻
              << std::flush;  // 立即刷新输出缓冲区

    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;  // 接收端负责释放报文，避免内存泄漏
        doomedMsg = nullptr;
    }
}  // handleMessage 结束

/**
 * @brief 仿真结束时输出累计接收条数。
 * 仿真结束时由内核调用，用于输出接收统计
 */
void TutorialSink::finish(void) {
    SIM_INFO(simlogger::LogCategory::Model) << "[教学接收端] " << sinkName_ << " 结束：共接收 "  // 打印接收端名称
              << received_ << " 条消息\n"                          // 续写累计接收条数
              << std::flush;  // 立即刷新输出缓冲区
}  // finish 结束

}  // namespace models  // 结束 models 命名空间
