#pragma once  // 头文件守卫：本头文件在同一编译单元中只会被包含一次，避免重复定义

#include "RadarScanUtils.h"  // 引入扫描公共类型：RadarTargetSnapshot、RadarScanResult 以及收集/探测/打印辅助函数

#include <omnetpp.h>  // 引入 OMNeT++ 仿真框架，提供 cSimpleModule、cMessage、simtime_t 等
#include <future>     // 引入 std::future，用于保存线程池尚未取回的探测结果
#include <string>     // 引入标准字符串，用于雷达标识符 radarId_
#include <vector>     // 引入动态数组，用于 pendingFutures_ 存放一批未完成的 future

namespace models {  // 进入本工程模型命名空间，与阻塞式 Radar 并列

/**
 * @brief 雷达（多线程非阻塞）。
 *
 * 与 Radar（阻塞版）不同：周期扫描时把任务 submit 到线程池后立刻返回仿真线程，
 * 不调用 future.get() 死等。随后用 pollEvent_ 按 pollInterval_ 反复调度，
 * 每次用 wait_for(0) 非阻塞探测所有 future 是否就绪；全部就绪后再打印结果，
 * 并按 lastScanTime_ + scanInterval_ 安排下一拍扫描。这样工作线程计算期间
 * 仿真时钟仍可推进，其它模块可继续处理事件。
 */
class RadarNonBlocking : public omnetpp::cSimpleModule {  // 声明非阻塞雷达模块，同样作为 OMNeT++ 简单模块参与事件调度
public:
    virtual ~RadarNonBlocking(void) {}
protected:  // 保护段：成员仅供本类及派生类使用
    std::string radarId_;                      // 雷达唯一标识，来自参数 radarId，用于日志区分多部雷达
    double latitude_ = 0.0;                    // 雷达纬度（度），默认 0，initialize 时从参数读取
    double longitude_ = 0.0;                   // 雷达经度（度），默认 0，initialize 时从参数读取
    double rangeKm_ = 0.0;                     // 探测半径（公里），超出则视为未探测到
    omnetpp::simtime_t scanInterval_;          // 两次扫描起始时刻之间的仿真间隔，来自参数 scanInterval
    omnetpp::simtime_t pollInterval_;          // 轮询 future 的仿真时间步长，来自参数 pollInterval，应远小于扫描周期
    omnetpp::simtime_t lastScanTime_;          // 最近一次 startScan 发生的仿真时刻，用于计算“上一拍 + 周期”作为下次扫描时间
    omnetpp::cMessage *scanEvent_ = nullptr;   // 扫描闹钟消息：到期则调用 startScan 提交新一批任务
    omnetpp::cMessage *pollEvent_ = nullptr;   // 轮询闹钟消息：到期则调用 pollPendingScans 查看 future 是否全部就绪
    std::vector<std::future<RadarScanResult>> pendingFutures_;  // 当前扫描周期已提交、尚未 get 的探测结果列表
    int scanCount_ = 0;                        // 已发起的扫描次数，startScan 入口自增
    int detectCount_ = 0;                      // 累计半径内命中次数，由 applyScanResult 更新

    /**
     * @brief 覆盖初始化：读参数、创建 scan/poll 两则消息、调度首次扫描
     */
    virtual void initialize(void) override;
    /**
     * @brief 覆盖消息处理：区分 scanEvent_ 与 pollEvent_，其它消息删除
     */
    virtual void handleMessage(omnetpp::cMessage *msg) override;
    /**
     * @brief 覆盖结束回调：取消并删除 pollEvent_、清空 future、打印统计
     */
    virtual void finish(void) override;

    /** @brief 收集快照并 submit；不等待，交给 pollPendingScans。 */
    /**
     * @brief 开始一次扫描：收集飞机快照、提交线程池、立即调用一次 poll（可能尚未就绪）
     */
    void startScan(void);

    /**
     * @brief 非阻塞查看 pendingFutures_。
     * @return true  全部算完并已打印，可以安排下一拍扫描
     * @return false 还在算，已预约 pollEvent_
     */
    /**
     * @brief 用 wait_for(0) 轮询；未齐则 schedule 下一次 pollEvent_，齐了则 get 打印并清空列表
     */
    bool pollPendingScans(void);
};

}  // namespace models  // 结束 models 命名空间
