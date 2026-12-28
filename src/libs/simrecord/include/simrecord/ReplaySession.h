#pragma once

/**
 * @file ReplaySession.h
 * @brief 按记录文件里的仿真时刻，把事实重新 publish 到 EventBus。
 *
 * 不恢复 OMNeT 未来事件集，也不重算模型。
 * 可以和正在运行的仿真、正在进行的录制同时进行。重发到 bind 的那条总线。
 * 要避免影响仿真，请绑定回放专用总线（ReplayService::bus），不要绑定仿真那条。
 * 命令类记录默认跳过，不重发退出、改时钟、建删模块。
 *
 * 使用示例：
 *   simrecord::ReplaySession replay;
 *   if (!replay.open("records/run.srec")) { 看 replay.lastError() }
 *   replay.bind(bus);
 *   replay.setScale(0);          // 0 = 尽快重发；1 = 按仿真秒对齐墙钟
 *   replay.seek(12.0);           // 从仿真时刻 12 秒处开始
 *   replay.play();
 *   replay.wait();
 */

#include "simrecord/Export.h"
#include "simrecord/RecordQuery.h"

#include <string>
#include <vector>

namespace simfw {
class EventBus;
}

namespace simrecord {

/** @brief 一次回放。不占用仿真线程，也不写入录制文件，除非调用方把回放绑到了录制器正在订阅的那条总线上。 */
class SIMRECORD_API ReplaySession {
public:
    ReplaySession(void);
    ~ReplaySession(void);

    /** @brief 读文件头、索引和每帧校验。版本不对或校验失败则拒绝，不发布任何帧。 */
    bool open(const std::string &path);

    void bind(simfw::EventBus &bus);          ///< 重发目标。play 之前调用
    void setScale(double scale);              ///< <=0 尽快；>0 时墙钟秒 = 仿真秒 / scale
    void setAllowCommands(bool allow);        ///< true 时连退出、改时钟、建删模块也重发
    bool seek(double simTimeSec);             ///< 跳到第一个不早于该仿真时刻的帧。播放中不能跳
    bool play(void);                              ///< 启动回放线程
    void pause(void);                             ///< 帧与帧之间停住
    void resume(void);                            ///< 继续
    void stop(void);                              ///< 请求结束并等待线程退出
    void wait(void);                              ///< 等到这一场放完

    bool playing(void) const;
    int published(void) const;                    ///< 实际 publish 出去的帧数（不含被跳过的命令）
    int skippedCommands(void) const;              ///< 因默认策略跳过的命令帧数
    std::string lastError(void) const;

    /**
     * @brief 在 open 成功之后，按主题和仿真时刻把帧拷出来。不重发到总线。
     * @param topic 空字符串表示全部
     * @param tEndSec < 0 表示不设上限
     */
    bool collectStored(const std::string &topic, double tBeginSec, double tEndSec,
                       std::vector<StoredFrame> *out) const;

    /**
     * @brief 按仿真时刻收集帧。规则与 queryBySimTime 相同，但用的是已经 open 的这份文件。
     * topics 为空表示全部主题。tEndSec < 0 表示不设上限。顺序由 order 决定。
     * 不启动回放线程，也不 publish。
     */
    bool collectStored(const std::vector<std::string> &topics, double tBeginSec, double tEndSec,
                       TimeOrder order, std::vector<StoredFrame> *out) const;

    /**
     * @brief 把 collectStored 的结果打成 querySerializedBySimTime 那种小端字节。
     * topic 为空表示全部主题。字节布局见 RecordQuery.h。
     */
    bool collectSerialized(const std::string &topic, double tBeginSec, double tEndSec, TimeOrder order,
                           std::vector<unsigned char> *out) const;
    /** @brief 多个主题的序列化查询。topics 为空表示全部主题。 */
    bool collectSerialized(const std::vector<std::string> &topics, double tBeginSec, double tEndSec,
                           TimeOrder order, std::vector<unsigned char> *out) const;

private:
    ReplaySession(const ReplaySession &);
    ReplaySession &operator=(const ReplaySession &);

    class Impl;
    Impl *impl_;
};

}  // namespace simrecord
