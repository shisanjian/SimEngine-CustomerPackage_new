#pragma once  // 防止头文件重复包含

#include <omnetpp.h>  // OMNeT++：cSimpleModule / cMessage / simtime_t 等
#include <string>     // std::string

namespace models {  // 必须与 config/ned 各分类 package.ned 中 @namespace(models) 一致

/**
 * @brief 【教学】示范模块：NED 参数读取 + 自定时事件 + 门发送。
 *
 * 仿真生命周期（必须掌握）：
 *   initialize()     —— 搭网后、跑事件前：读参数、创建定时消息、scheduleAt
 *   handleMessage()  —— 每个到达本模块的消息/事件都会进这里
 *   finish()         —— 仿真结束：打印统计、释放资源（消息也可在析构里删）
 *
 * 配套 NED：TutorialModule.ned
 * 配套场景：TutorialScenario.ned
 */
class TutorialModule : public omnetpp::cSimpleModule {
public:
    virtual ~TutorialModule(void) {}
protected:
    // ---------- 从 NED 读入后缓存的成员（普通参数读一次即可）----------
    std::string moduleName_;           ///< 模块显示名称（来自 NED）
    bool enableVerbose_ = true;        ///< 是否打印详细控制台日志
    int maxTicks_ = 0;                 ///< 最大节拍次数
    int lessonId_ = 0;                 ///< 课程/报文 kind 标识
    double gain_ = 1.0;                ///< 增益系数，参与 score 计算
    double distanceM_ = 0.0;           ///< 示例距离参数（米）
    omnetpp::simtime_t tickInterval_;  ///< 节拍调度周期（仿真时间）

    // ---------- 运行时状态 ----------
    int tickCount_ = 0;                      ///< 已执行节拍数
    omnetpp::cMessage *tickEvent_ = nullptr; ///< 自调度“节拍”定时消息

    /** @brief 阶段0初始化：读 NED、调度首拍。 */
    virtual void initialize(void) override;
    /** @brief 处理定时节拍或外来入门消息。 */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 仿真结束回调：打印统计并释放定时消息。 */
    virtual void finish(void) override;
    /** @brief 执行一拍业务：读 volatile、发门消息、再调度。 */
    void doTick(void);
};

/**
 * @brief 【教学】最简接收端：演示门接收与消息所有权（delete）。
 */
class TutorialSink : public omnetpp::cSimpleModule {
public:
    virtual ~TutorialSink(void) {}
protected:
    std::string sinkName_; ///< 接收端显示名称（来自 NED）
    int received_ = 0;     ///< 已接收消息条数

    /** @brief 初始化：读取 sinkName 并打印。 */
    virtual void initialize(void) override;
    /** @brief 处理入门消息：计数后 delete。 */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /** @brief 仿真结束：输出累计接收数。 */
    virtual void finish(void) override;
};

}  // namespace models
