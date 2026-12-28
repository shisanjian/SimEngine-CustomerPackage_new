#include "RadarNonBlocking.h"  // 包含非阻塞雷达类声明及 pendingFutures_、pollPendingScans 等接口

#include "simfw/ThreadPool.h"  // 包含全局线程池，用于异步执行 detectOneTarget 而不阻塞仿真线程

#include <chrono>    // 提供 std::chrono::seconds(0)，供 future.wait_for 做零超时非阻塞查询
#include "simlogger/SimLogger.h"  // 提供 std::cout / std::flush，用于打印扫描过程

using namespace omnetpp;  // 引入 OMNeT++ 命名空间，便于直接使用 cMessage、simTime、scheduleAt 等

namespace models {  // 进入 models 命名空间，与头文件中的 RadarNonBlocking 对应

/**
 * @brief 向 OMNeT++ 内核注册本模块，使 NED 中的 RadarNonBlocking 可以实例化
 */
Define_Module(RadarNonBlocking);

/**
 * @brief 仿真开始时调用一次：读参数并挂上首次扫描事件
 */
void RadarNonBlocking::initialize(void) {
    radarId_ = par("radarId").stdstringValue();  // 读取雷达 ID 字符串
    latitude_ = par("latitude");                 // 读取雷达纬度
    longitude_ = par("longitude");               // 读取雷达经度
    rangeKm_ = par("rangeKm");                   // 读取探测半径（公里）
    scanInterval_ = par("scanInterval");         // 读取两次扫描之间的仿真时间间隔
    pollInterval_ = par("pollInterval");         // 读取轮询 future 的仿真时间步长（非阻塞等待的“再看一眼”间隔）

    SIM_INFO(simlogger::LogCategory::Model) << "[雷达-非阻塞] " << radarId_ << " 初始化，位置=(" << latitude_ << ", "  // 打印雷达 ID
              << longitude_ << ")，半径=" << rangeKm_ << "公里，扫描周期=" << scanInterval_  // 续写经度、半径、周期
              << "秒，轮询间隔=" << pollInterval_ << "秒（wait_for(0)+pollEvent_）时刻="  // 标明轮询方式
              << simTime() << "\n" << std::flush;  // 续写时刻并刷新

    scanEvent_ = new cMessage("scanEvent");              // 创建扫描定时消息，到期触发 startScan
    pollEvent_ = new cMessage("pollEvent");              // 创建轮询定时消息，到期触发 pollPendingScans
    scheduleAt(simTime() + scanInterval_, scanEvent_);   // 在当前时刻加上一个扫描周期后首次扫描（与阻塞版首次调度方式一致）
}  // 初始化结束；pollEvent_ 此时尚未调度，等有未完成 future 时再挂

/**
 * @brief 根据消息类型分流：扫描、轮询、或丢弃未知消息
 */
void RadarNonBlocking::handleMessage(cMessage *msg) {
    if (msg == scanEvent_) {  // 扫描闹钟到时：应发起新一轮探测任务提交
        startScan();  // 收集快照、submit 到线程池，并立刻尝试 poll 一次
        if (pendingFutures_.empty()) {  // 若没有挂起的 future（无父网、无飞机、或 poll 已在本拍全部取完）
            const omnetpp::simtime_t next = lastScanTime_ + scanInterval_;  // 计算“上次扫描时刻 + 扫描周期”作为理想下一拍时间
            scheduleAt(next > simTime() ? next : simTime(), scanEvent_);  // 若理想时刻仍在未来则等到该时刻；否则立即（当前时刻）再扫，避免调度到过去
        }  // 若仍有 pending future，则由 pollPendingScans 负责继续轮询，完成后再调度 scanEvent_
        return;  // 扫描消息处理完毕，不再往下判断 poll
    }  // 不是 scanEvent_，继续判断是否为轮询消息
    if (msg == pollEvent_) {  // 轮询闹钟到时：检查工作线程是否已算完
        if (pollPendingScans()) {  // 若返回 true，表示全部 future 已就绪、结果已打印、列表已清空
            const omnetpp::simtime_t next = lastScanTime_ + scanInterval_;  // 按扫描起始时刻对齐下一拍，而不是按“算完时刻”再加周期
            scheduleAt(next > simTime() ? next : simTime(), scanEvent_);  // 下一拍仍在未来则预约；若计算耗时超过一个周期则立即再扫
        }  // 若返回 false，pollPendingScans 内部已再次预约 pollEvent_，此处无需调度扫描
        return;  // 轮询消息处理完毕
    }  // 既不是扫描也不是轮询
    {
        cMessage *doomedMsg = msg;
        delete doomedMsg;  // 删除未知消息，防止泄漏
        doomedMsg = nullptr;
    }
}  // handleMessage 结束

/**
 * @brief 发起一次扫描：只负责采样和提交，不在此阻塞等待结果
 */
void RadarNonBlocking::startScan(void) {
    ++scanCount_;               // 扫描序号加一
    lastScanTime_ = simTime();  // 记录本拍扫描开始的仿真时刻，供后续计算下一拍扫描时间
    if (!(getParentModule())) {   // 没有父网络则无法遍历飞机模块
        EV << "[雷达-非阻塞] " << radarId_ << " 找不到父网络\n";  // 写事件日志
        pendingFutures_.clear();  // 清空可能残留的 future，使 handleMessage 走“无挂起任务则立刻预约下次扫描”分支
        return;  // 中止本拍提交
    }  // 父模块存在

    const std::vector<RadarTargetSnapshot> targets = collectAircraftSnapshots(this);  // 收集当前时刻全部飞机快照（值语义，可安全交给工作线程）

    SIM_INFO(simlogger::LogCategory::Model) << "-------- [雷达-非阻塞 " << radarId_ << "] 第 " << scanCount_  // 打印扫描横幅：雷达 ID 与序号
              << " 次扫描 时刻=" << simTime() << "秒 位置=(" << latitude_ << ", "  // 打印仿真时刻与纬度
              << longitude_ << ") 半径=" << rangeKm_ << "公里 任务数="  // 打印经度与探测半径
              << targets.size() << " --------\n";  // 打印本拍提交的任务数量

    if (targets.empty()) {  // 场景中没有飞机
        SIM_INFO(simlogger::LogCategory::Model) << "  （场景中无飞机目标）时刻=" << simTime() << "\n" << std::flush;  // 提示空场景与时刻并刷新
        pendingFutures_.clear();  // 确保无挂起任务，调用方将按扫描周期预约下一拍
        return;  // 不提交线程池
    }  // 有目标，开始并行探测

    simfw::ThreadPool &pool = simfw::defaultThreadPool();  // 获取全局线程池引用
    pendingFutures_.clear();                 // 丢弃上一周期残留（正常路径上一周期应已清空；此处防御性清理）
    pendingFutures_.reserve(targets.size());  // 按目标数预留容量，减少 vector 扩容

    const double radarLat = latitude_;    // 捕获用纬度副本，避免 lambda 引用成员
    const double radarLon = longitude_;   // 捕获用经度副本
    const double rangeKm = rangeKm_;      // 捕获用半径副本

    for (std::size_t i = 0; i < targets.size(); ++i) {  // 为每架飞机提交一个探测任务
        RadarTargetSnapshot snap = targets[i];  // 复制快照，按值进入 lambda
        pendingFutures_.push_back(pool.submit(  // 提交任务并把 future 存入待轮询列表（不在此 get）
            [radarLat, radarLon, rangeKm, snap](void) -> RadarScanResult {  // 工作线程只使用捕获的值，不碰仿真对象
                return detectOneTarget(radarLat, radarLon, rangeKm, snap);  // 计算距离并判定是否在半径内
            }));  // submit 立即返回，仿真线程继续
    }  // 全部任务已入队

    pollPendingScans();  // 立刻非阻塞检查一次：若线程池极快已算完则可当场打印；否则内部会调度 pollEvent_
}  // startScan 结束；仿真线程此时已回到事件循环，计算可在后台继续

/**
 * @brief 非阻塞轮询：未齐则预约再看，齐了则取结果并返回 true
 */
bool RadarNonBlocking::pollPendingScans(void) {
    bool allReady = true;  // 先假设全部就绪，循环中发现未完成则改为 false
    for (std::size_t i = 0; i < pendingFutures_.size(); ++i) {  // 逐个检查挂起的 future
        if (!(pendingFutures_[i].valid())) {  // 无效 future（已 get 过或未关联任务）跳过，不参与就绪判断
            continue;  // 检查下一个
        }  // future 有效
        if (pendingFutures_[i].wait_for(std::chrono::seconds(0)) !=  // 零超时等待：立即返回，不阻塞仿真线程
            std::future_status::ready) {  // 若状态不是 ready，说明该任务仍在工作线程中计算
            allReady = false;  // 标记本拍尚未全部完成
            break;             // 已确定未齐，无需再查后续 future
        }  // 该 future 已就绪，继续检查下一个
    }  // 就绪检查循环结束

    if (!(allReady)) {  // 仍有任务未完成
        if ((pollEvent_) && (!(pollEvent_->isScheduled()))) {  // poll 消息存在且当前不在 FES 中（避免重复 schedule 同一消息导致断言失败）
            scheduleAt(simTime() + pollInterval_, pollEvent_);  // 在 pollInterval_ 之后再来一轮非阻塞检查
        }  // 若已调度则保持原预约，不重复插入
        return false;  // 告诉调用方：还不能安排下一拍扫描
    }  // 全部就绪（或列表为空 / 全是无效 future），下面取结果

    int foundInRange = 0;  // 本周期半径内命中数
    for (std::size_t i = 0; i < pendingFutures_.size(); ++i) {  // 按顺序取出每个已就绪结果
        if (!(pendingFutures_[i].valid())) {  // 跳过无效 future，避免对空 future 调用 get 抛异常
            continue;  // 处理下一个
        }  // 有效且（由前面循环保证）已就绪
        applyScanResult(pendingFutures_[i].get(), radarId_, &foundInRange, &detectCount_);  // get 此时应立即返回；打印并更新命中计数
    }  // 全部结果已消费
    if ((foundInRange == 0) && (!(pendingFutures_.empty()))) {  // 提交过任务但半径内一个都没命中
        SIM_INFO(simlogger::LogCategory::Model) << "  （本周期探测半径内无目标）时刻=" << simTime() << "\n";  // 打印空结果与时刻
    }  // 空列表时不打印该句（无飞机场景已在 startScan 提示过）
    SIM_INFO(simlogger::LogCategory::Model) << std::flush;     // 刷新控制台输出
    pendingFutures_.clear();     // 清空列表，表示本周期探测结束
    return true;                 // 调用方可按 lastScanTime_ + scanInterval_ 调度下一拍 scanEvent_
}  // pollPendingScans 结束

/**
 * @brief 仿真结束：释放轮询消息并打印统计，避免消息残留
 */
void RadarNonBlocking::finish(void) {
    if (pollEvent_) {  // 若轮询消息仍存在（可能还挂在 FES 上）
        cancelAndDelete(pollEvent_);  // 从事件队列取消并 delete，防止结束阶段仍投递到已销毁模块
        pollEvent_ = nullptr;         // 置空指针，避免悬空
    }  // scanEvent_ 若仍被调度，由 OMNeT++ 模块析构路径处理（本函数未单独 cancel）
    pendingFutures_.clear();  // 丢弃未取回的 future；析构 future 可能阻塞等到任务结束，避免仿真退出后仍访问模块
    SIM_INFO(simlogger::LogCategory::Model) << "[雷达-非阻塞] " << radarId_ << " 结束，扫描=" << scanCount_  // 打印雷达 ID 与扫描次数
              << "，累计命中=" << detectCount_ << " 时刻=" << simTime() << std::endl;  // 打印命中次数与结束时刻
}  // finish 结束

}  // namespace models  // 结束 models 命名空间
