#pragma once

/**
 * @file Recorder.h
 * @brief 把总线消息和仿真事实写进记录文件。仿真线程只入队，单独一条写线程落盘。
 *
 * 使用示例：
 *   simrecord::RecordOptions opt;
 *   opt.scenario = "CombatScenario";
 *   simrecord::Recorder::instance().start("records/20260928_145012_交战.srec", opt);
 *   // 模型在算出位置、探测、发射、命中时调用 note*。没开始录制时这些调用立刻返回。
 *   simrecord::Recorder::instance().attach(bus);  // 同时录下 State/Heartbeat 等总线消息
 *   simrecord::Recorder::instance().stop();       // 写索引和校验，写线程结束后返回
 *
 * 不使用线程池：多个工人并行写会打乱帧顺序。
 */

#include "simrecord/Export.h"
#include "simrecord/Facts.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace simfw {
class EventBus;
}

namespace simrecord {

/** @brief 一场录制的选项。holdWriter 只用于把队列撑满以观察丢帧，生产保持 false。 */
struct RecordOptions {
    std::size_t queueCapacity = 4096;  ///< 待写队列上限，满了丢新帧并计数
    bool holdWriter = false;           ///< true 时写线程先不取队列
    std::string runStorePath;          ///< 非空则追加一行运行记录
    std::string operatorName;          ///< 写入运行记录的操作者
    std::string scenario;              ///< 写入运行记录的场景名
    std::string topic;                 ///< 这次录制的主题描述，写入运行摘要
};

/**
 * @brief 用本地墙钟时间戳和主题拼一个不重复的记录文件路径。
 * 形如 records/20260928_145012_123_主题.srec。同名已存在时追加 _2、_3。
 * @param wallMs <=0 时取调用这一刻的墙钟毫秒
 */
SIMRECORD_API std::string makeRecordFileName(const std::string &directory,
                                             const std::string &topic,
                                             int64_t wallMs);

/**
 * @brief 进程内录制器。同一时间只录一个文件。
 * 命令类主题（退出、改时钟、创建模块、删除模块）会写入文件，回放默认不重发。
 */
class SIMRECORD_API Recorder {
public:
    static Recorder &instance();

    /**
     * @brief 打开记录文件并启动写线程。成功后，模型的 note* 和已经 attach 的总线消息才会入队。
     *
     * 按这个顺序做：
     * 1. 查录制权限。认证关闭时直接通过；没有权限则失败，lastError 为「没有录制权限」。
     * 2. 已经在录制则失败。同一时间只写一个文件。
     * 3. 按 path 逐级创建父目录。目录已存在也继续。
     * 4. 以二进制、截断方式打开 path。打不开则失败。同名旧文件会被清空。
     * 5. 写入 32 字节文件头：魔数 SIMREC01、版本 1、头长度 32，其余填 0。
     * 6. 清空内存索引和待写队列。帧序号从 1 重新计。队列容量取 options.queueCapacity，小于 1 时按 1。
     * 7. 清掉暂停和停止标志，记下路径，然后把 recording 置为真。
     * 8. 启动写线程。它从队列取出帧，追加到刚才打开的文件里。
     * 9. runStorePath 非空时，往运行摘要里追加一行（墙钟、操作者、场景、主题、文件路径）。
     *    这一行写失败不取消已经开始的录制。
     *
     * 这里不订阅总线。要同时录下 State、Heartbeat 等消息，成功后再调用 attach。
     * 回放正在进行时也可以开始录制，两边用的不是同一个 EventBus。
     * @return 文件已打开且写线程已启动时为 true
     */
    bool start(const std::string &path, const RecordOptions &options = RecordOptions());

    /** @brief 停止接收新帧，把队列写完，写上索引和文件尾。未在录制时直接成功。 */
    bool stop();

    bool recording() const;                 ///< 是否还在接收新帧
    /** @brief 暂停追加。仿真继续跑，暂停期间的事实不进当前文件。没在录制时失败。 */
    bool pauseRecording();
    /** @brief 继续往当前这场的同一个文件追加。 */
    bool resumeRecording();
    bool recordingPaused() const;
    void setWriterHold(bool hold);          ///< 按住或放开写线程
    void attach(simfw::EventBus &bus);      ///< 订阅已知主题，在总线线程上编码后入队
    void detach();                          ///< 取消订阅。销毁 EventBus 之前要调用

    void noteManeuver(const ManeuverFact &fact);    ///< 一拍位置
    void noteDetection(const DetectionFact &fact);  ///< 一次探测
    void noteLaunch(const LaunchFact &fact);        ///< 一次发射成功
    void noteHit(const HitFact &fact);              ///< 一次命中
    void noteHostQuit(const std::string &reason, double simTimeSec);  ///< 命令：退出。会记录，默认不回放

    uint64_t accepted() const;              ///< 成功入队的帧数
    uint64_t dropped() const;               ///< 因队列满丢弃的帧数
    uint64_t bytesWritten() const;          ///< 写线程已写入的字节
    std::string lastError() const;
    std::string path() const;               ///< 当前或最近一次记录文件路径

private:
    Recorder();
    ~Recorder();
    Recorder(const Recorder &);
    Recorder &operator=(const Recorder &);

    class Impl;
    Impl *impl_;
};

/** @brief 下面四个自由函数转给 Recorder 单例，模型代码少写一层 instance()。 */
inline void noteManeuver(const ManeuverFact &fact) { Recorder::instance().noteManeuver(fact); }
inline void noteDetection(const DetectionFact &fact) { Recorder::instance().noteDetection(fact); }
inline void noteLaunch(const LaunchFact &fact) { Recorder::instance().noteLaunch(fact); }
inline void noteHit(const HitFact &fact) { Recorder::instance().noteHit(fact); }

}  // namespace simrecord
