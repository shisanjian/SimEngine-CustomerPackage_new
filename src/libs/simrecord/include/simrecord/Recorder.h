#pragma once

/**
 * @file Recorder.h
 * @brief 把总线消息和仿真事实写进记录文件。仿真线程只入队，单独一条写线程落盘。
 *
 * 默认不记录任何主题。只有名单里存在、并且 record 为 true 的主题才会入队。
 * 启动时由 SimHost 读取 config/record.json。运行中用下面的增删改查改名单，立刻生效，不写回文件。
 * 下次启动仍以配置文件为准。
 *
 * 可编译的逐步示例在 src/tests/test_record_replay/main.cpp 的 teachTopicRecording。
 * 模型不调用 note*。模型 publishFact，记录插件过滤后再调用 note*。
 * attach 会订阅状态、心跳等总线消息；主题没打开时这些回调直接丢掉，不计丢帧。
 *
 * 不使用线程池：多个工人并行写会打乱帧顺序。
 */

#include "simrecord/Export.h"
#include "simrecord/Facts.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simfw {
class EventBus;
}

namespace simrecord {

/**
 * @brief 一条主题的记录开关。
 * 名单里没有这项时不记录。有这项但 record 为 false 时也不记录，查询仍能看到它。
 */
struct TopicRecord {
    std::string topic;   ///< 主题名，与总线上的 topic() 相同，例如 simrecord/maneuver
    bool record = true; ///< true 才写入当前记录文件
};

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
 * 主题名单默认是空的，空名单表示什么都不记。
 */
class SIMRECORD_API Recorder {
public:
    static Recorder &instance(void);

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
    bool stop(void);

    bool recording(void) const;                 ///< 是否还在接收新帧
    /** @brief 暂停追加。仿真继续跑，暂停期间的事实不进当前文件。没在录制时失败。 */
    bool pauseRecording(void);
    /** @brief 继续往当前这场的同一个文件追加。 */
    bool resumeRecording(void);
    bool recordingPaused(void) const;
    void setWriterHold(bool hold);          ///< 按住或放开写线程
    void attach(simfw::EventBus &bus);      ///< 订阅已知主题，在总线线程上编码后入队
    void detach(void);                          ///< 取消订阅。销毁 EventBus 之前要调用

    void noteManeuver(const ManeuverFact &fact);    ///< 一拍位置
    void noteDetection(const DetectionFact &fact);  ///< 一次探测
    void noteLaunch(const LaunchFact &fact);        ///< 一次发射成功
    void noteHit(const HitFact &fact);              ///< 一次命中
    void noteHostQuit(const std::string &reason, double simTimeSec);  ///< 命令：退出。会记录，默认不回放

    /**
     * @brief 记下当前仿真秒。引擎在执行每个事件之前调用。
     * 机动、探测、发射、命中、心跳用它们自己结构体里的仿真秒，不用这个值。
     * 状态、退出、改时钟、建模块、删模块、模块操作结果没有自己的仿真秒，帧上的时刻用这里最近一次记下的值。
     * 还没人调用时，这个值是 0。
     */
    void setSimTimeSec(double simTimeSec);
    /** @brief 最近一次 setSimTimeSec 写入的仿真秒。 */
    double simTimeSec(void) const;

    /**
     * @brief 用配置文件整份替换当前主题名单。成功后旧名单不再保留。
     *
     * 文件是 JSON，允许 // 行注释。必须有 topics 数组，可以是空数组，空数组表示什么都不记。
     * 数组元素有两种写法：
     *   字符串                     主题名，record 当作 true
     *   {"name":"...","record":true/false}   没写 record 时当作 true
     * 同一个名字出现多次时，后面的 record 覆盖前面的，名单里只留一条。
     *
     * 打不开、不是上述格式、name 为空、record 不是 true/false 时返回 false。
     * 失败不改当前名单。原因在 lastError。
     */
    bool loadTopicConfig(const std::string &path);

    /**
     * @brief 增加一个主题，record 设为 true。
     * 名字为空时失败，lastError 为「主题名为空」。
     * 名单里已经有这个名字时失败，lastError 为「主题已存在」，不改原来的开关。
     */
    bool addTopic(const std::string &topic);
    /**
     * @brief 一次增加多个主题，已存在或名字为空的跳过。
     * @return 新加上的个数。一个都没加上且列表非空时，lastError 是最后一条跳过原因。
     */
    int addTopics(const std::vector<std::string> &topics);
    /**
     * @brief 从名单删掉一个主题。删掉后这个主题不再记录，查询也看不到。
     * 名单里没有时失败，lastError 为「主题不存在」。
     */
    bool removeTopic(const std::string &topic);
    /**
     * @brief 一次删掉多个。名单里没有的名字跳过。
     * @return 实际删掉的个数
     */
    int removeTopics(const std::vector<std::string> &topics);
    /**
     * @brief 修改一个已有主题的开关。不新增。
     * 名单里没有时失败，lastError 为「主题不存在」。
     * record 为 false 时这项还在，queryTopic 能查到，但 note* 和总线回调不再入队。
     */
    bool updateTopic(const std::string &topic, bool record);
    /**
     * @brief 一次修改多个已有主题的开关。名单里没有的跳过，不新增。
     * @return 实际改到的个数。开关值与原来相同也算改到。
     */
    int updateTopics(const std::vector<TopicRecord> &topics);
    /**
     * @brief 查一个主题在不在名单里。
     * @param record 非空时写出开关。主题不存在时写成 false。
     * @return 名单里有这项时为 true，与 record 是开是关无关
     */
    bool queryTopic(const std::string &topic, bool *record) const;
    /** @brief 查出全部主题，顺序与加入顺序一致。配置文件按文件里的顺序。 */
    std::vector<TopicRecord> queryTopics(void) const;
    /**
     * @brief 按给出的名字查。结果顺序与 topics 一致。
     * 名单里没有的名字不出现在结果里，所以结果可能比 topics 短。
     */
    std::vector<TopicRecord> queryTopics(const std::vector<std::string> &topics) const;
    /** @brief 名单里有这项，并且 record 为 true。关闭或不存在都返回 false。 */
    bool topicEnabled(const std::string &topic) const;

    uint64_t accepted(void) const;              ///< 成功入队的帧数
    uint64_t dropped(void) const;               ///< 因队列满丢弃的帧数
    uint64_t bytesWritten(void) const;          ///< 写线程已写入的字节
    std::string lastError(void) const;
    std::string path(void) const;               ///< 当前或最近一次记录文件路径

private:
    Recorder(void);
    ~Recorder(void);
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
