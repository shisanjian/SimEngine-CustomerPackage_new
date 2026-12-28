#pragma once  // 头文件守卫：本头文件在同一编译单元中只会被包含一次，避免重复定义

#include <omnetpp.h>  // 引入 OMNeT++ 仿真框架头文件，提供 cSimpleModule、cMessage、simtime_t 等类型
#include <string>     // 引入标准字符串库，用于存储雷达标识符 radarId_

namespace models {  // 进入本工程模型命名空间，避免与其它模块的 Radar 类名冲突

/**
 * @brief 雷达（多线程阻塞）。
 *
 * 本模块模拟一部固定位置的雷达：每个扫描周期先收集场景中全部飞机快照，
 * 再把“单目标探测”任务 submit 到全局线程池并行计算；随后在仿真线程上
 * 对每个 future 调用 get() 阻塞等待全部结果返回，打印探测结果后再
 * scheduleAt 安排下一次扫描。因此仿真时间在 get() 期间不会推进，
 * 属于“计算阻塞仿真主线程”的实现。
 */
class Radar : public omnetpp::cSimpleModule {  // 声明阻塞式雷达模块，继承 OMNeT++ 简单模块以便收发自调度消息
public:
    virtual ~Radar(void) {}
protected:  // 保护段：仅本类及派生类可访问成员，符合 OMNeT++ 模块封装习惯
    std::string radarId_;                      // 雷达唯一标识字符串，来自 NED/ini 参数 radarId，用于日志区分多部雷达
    double latitude_ = 0.0;                    // 雷达纬度（度），默认 0；initialize() 中从参数 latitude 读取
    double longitude_ = 0.0;                   // 雷达经度（度），默认 0；initialize() 中从参数 longitude 读取
    double rangeKm_ = 0.0;                     // 雷达探测半径（公里），超出该距离的飞机视为未探测到
    omnetpp::simtime_t scanInterval_;          // 两次扫描之间的仿真时间间隔，来自参数 scanInterval
    omnetpp::cMessage *scanEvent_ = nullptr;   // 自调度扫描定时消息指针；initialize 中 new，模块析构由 OMNeT++ 回收未取消消息
    int scanCount_ = 0;                        // 已执行扫描次数计数器，每次 performScan 入口自增，finish 时打印
    int detectCount_ = 0;                      // 累计探测命中次数（半径内目标），由 applyScanResult 递增

    /**
     * @brief 覆盖基类初始化：读参数、打日志、创建并首次调度 scanEvent_
     */
    virtual void initialize(void) override;
    /**
     * @brief 覆盖消息处理：仅响应 scanEvent_，其它消息删除丢弃
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /**
     * @brief 覆盖仿真结束回调：向标准输出打印扫描与命中统计
     */
    virtual void finish(void) override;
    /**
     * @brief 执行一次完整扫描：收集快照、提交线程池、阻塞 get 结果并打印
     */
    void performScan(void);
};

}  // namespace models  // 结束 models 命名空间
