#include "Radar.h"           // 包含本模块类声明，提供 Radar 成员与接口定义
#include "RadarScanUtils.h"  // 包含雷达扫描工具：飞机快照收集、单目标探测、结果打印等公共函数

#include "simfw/ThreadPool.h"  // 包含仿真框架全局线程池，用于并行执行 detectOneTarget

#include <future>    // 提供 std::future，用于接收线程池 submit 返回的异步探测结果
#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush，用于向控制台打印扫描过程
#include <vector>    // 提供 std::vector，用于保存目标快照列表与 future 列表

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，使 cMessage、simTime、EV 等可直接书写

namespace models {  // 进入 models 命名空间，与头文件中的 Radar 定义对应

/**
 * @brief OMNeT++ 模块注册宏：把 C++ 类 Radar 注册到仿真内核，使 NED 中的 Radar 能实例化
 */
Define_Module(Radar);

/**
 * @brief 仿真开始时由内核调用一次，完成参数读取与首次扫描调度
 */
void Radar::initialize(void) {
    radarId_ = par("radarId").stdstringValue();  // 从模块参数读取雷达 ID，转为 std::string 存入成员
    latitude_ = par("latitude");                 // 读取雷达纬度（OMNeT++ 参数可隐式转为 double）
    longitude_ = par("longitude");               // 读取雷达经度
    rangeKm_ = par("rangeKm");                   // 读取探测半径（公里）
    scanInterval_ = par("scanInterval");         // 读取扫描周期（仿真时间，单位由 NED 声明，通常为秒）

    SIM_INFO(simlogger::LogCategory::Model) << "[雷达-阻塞] " << radarId_ << " 初始化，位置=(" << latitude_ << ", "  // 打印雷达 ID
              << longitude_ << ")，半径=" << rangeKm_ << "公里，周期=" << scanInterval_  // 续写经度、半径、周期
              << "秒（submit 后 get 等待）时刻=" << simTime() << "\n" << std::flush;  // 标明阻塞等待、时刻并刷新

    scanEvent_ = new cMessage("scanEvent");                  // 在堆上创建名为 scanEvent 的自调度消息，作为扫描闹钟
    scheduleAt(simTime() + scanInterval_, scanEvent_);       // 把该消息安排到“当前仿真时刻 + 扫描周期”到达，触发第一次扫描
}  // 初始化结束；此后由 handleMessage 周期性驱动 performScan

/**
 * @brief 每当有消息送达本模块时由内核调用
 */
void Radar::handleMessage(cMessage *msg) {
    if (msg != scanEvent_) {  // 若不是本模块自己的扫描定时消息（例如误投递的其它消息）
        {
            cMessage *doomedMsg = msg;
            delete doomedMsg;           // 释放该未知消息，避免内存泄漏
            doomedMsg = nullptr;
        }
        return;               // 提前返回，不执行扫描
    }  // 确认是 scanEvent_ 后继续
    performScan();                                    // 执行一次阻塞式扫描（内部会 future.get 等到线程池算完）
    scheduleAt(simTime() + scanInterval_, scanEvent_);  // 扫描结束后再预约下一次扫描，形成固定周期循环
}  // 本拍消息处理结束；scanEvent_ 不 delete，继续复用

/**
 * @brief 一次完整探测流程：采样 → 并行计算 → 阻塞取回 → 打印
 */
void Radar::performScan(void) {
    ++scanCount_;  // 扫描次数加一，表示本周期扫描已开始
    if (!(getParentModule())) {  // 若没有父模块（网络未正确挂载），无法遍历场景中的飞机
        EV << "[雷达-阻塞] " << radarId_ << " 找不到父网络\n";  // 向事件日志报告异常
        return;  // 中止本次扫描，不提交任何任务
    }  // 父模块存在，可以收集目标

    const std::vector<RadarTargetSnapshot> targets = collectAircraftSnapshots(this);  // 遍历网络收集全部飞机位置/标识快照（值拷贝，供工作线程使用）

    SIM_INFO(simlogger::LogCategory::Model) << "-------- [雷达-阻塞 " << radarId_ << "] 第 " << scanCount_  // 向控制台打印本周期扫描横幅：雷达 ID 与扫描序号
              << " 次扫描 时刻=" << simTime() << "秒 位置=(" << latitude_ << ", "  // 打印当前仿真时刻与雷达纬度
              << longitude_ << ") 半径=" << rangeKm_ << "公里 任务数="  // 打印经度、探测半径
              << targets.size() << " --------\n";  // 打印待探测目标数量（每个目标对应一个线程池任务）

    if (targets.empty()) {  // 若场景中没有任何飞机
        SIM_INFO(simlogger::LogCategory::Model) << "  （场景中无飞机目标）时刻=" << simTime() << "\n" << std::flush;  // 打印空场景与时刻并立即刷新
        return;  // 无需提交线程池，直接结束本周期
    }  // 存在目标，继续并行探测

    simfw::ThreadPool &pool = simfw::defaultThreadPool();  // 取得全局默认线程池引用，用于提交探测任务
    std::vector<std::future<RadarScanResult>> futures;     // 声明 future 数组，每个元素对应一架飞机的异步探测结果
    futures.reserve(targets.size());                       // 预分配容量，避免循环中反复扩容

    const double radarLat = latitude_;    // 拷贝纬度到局部常量，供 lambda 按值捕获（避免工作线程读成员时与仿真线程竞争）
    const double radarLon = longitude_;   // 拷贝经度到局部常量，同样按值传入工作线程
    const double rangeKm = rangeKm_;      // 拷贝探测半径到局部常量

    for (std::size_t i = 0; i < targets.size(); ++i) {  // 遍历每一个飞机快照，逐个提交探测任务
        RadarTargetSnapshot snap = targets[i];  // 复制第 i 个目标快照到局部变量，供 lambda 按值捕获
        futures.push_back(pool.submit(  // 向线程池提交任务，并把返回的 future 追加到列表
            [radarLat, radarLon, rangeKm, snap](void) -> RadarScanResult {  // 按值捕获雷达位置、半径和目标快照；工作线程内不访问 OMNeT++ 对象
                return detectOneTarget(radarLat, radarLon, rangeKm, snap);  // 计算该目标相对雷达的距离并判断是否在探测半径内
            }));  // lambda 结束；submit 立即返回，计算在工作线程异步进行
    }  // 全部目标已提交

    int foundInRange = 0;  // 本周期半径内命中计数，传给 applyScanResult 累加
    for (std::size_t i = 0; i < futures.size(); ++i) {  // 按提交顺序依次取回每个异步结果
        applyScanResult(futures[i].get(), radarId_, &foundInRange, &detectCount_);  // get() 阻塞直到该任务完成，再打印结果并更新计数
    }  // 所有 future 已取完，仿真线程在此期间被阻塞、仿真时钟不走
    if (foundInRange == 0) {  // 若本周期没有任何目标落在探测半径内
        SIM_INFO(simlogger::LogCategory::Model) << "  （本周期探测半径内无目标）时刻=" << simTime() << "\n";  // 打印空结果与时刻
    }  // 有命中则 applyScanResult 已自行打印各目标信息
    SIM_INFO(simlogger::LogCategory::Model) << std::flush;  // 刷新标准输出，确保本周期日志立即出现在控制台
}  // performScan 结束，调用方随后 scheduleAt 下一拍

/**
 * @brief 仿真结束时由内核调用，用于汇总本模块统计
 */
void Radar::finish(void) {
    SIM_INFO(simlogger::LogCategory::Model) << "[雷达-阻塞] " << radarId_ << " 结束，扫描=" << scanCount_  // 打印雷达 ID 与总扫描次数
              << "，累计命中=" << detectCount_ << " 时刻=" << simTime() << std::endl;  // 打印命中次数与结束时刻
}  // finish 结束

}  // namespace models  // 结束 models 命名空间
