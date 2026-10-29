#pragma once

/**
 * @file RecordQuery.h
 * @brief 从已经封口的 .srec 里按仿真时刻查帧。不重放到总线，也不重算模型。
 *
 * 查之前要先 stop，索引和文件尾写完才能打开。插件自己的 .plg 不能用这些函数查。
 * 逐步示例在 src/tests/test_record_replay/main.cpp 的 teachTopicRecording。
 */

#include "simrecord/Export.h"
#include "simrecord/Facts.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simrecord {

/**
 * @brief 查询结果的排列方向。
 * 先比仿真秒。仿真秒相同再比记录序号 seq。倒序是把这个顺序整段反过来。
 */
enum class TimeOrder {
    Ascending = 0,   ///< 仿真时刻从小到大
    Descending = 1   ///< 仿真时刻从大到小
};

/**
 * @brief 记录文件里的一帧。
 * simTimeSec 是帧头上的仿真秒：事实用自己的 simTimeSec，没有自带时刻的总线消息用录制器当时的仿真秒。
 * payload 是该主题编码后的字节，要用对应的 decodeStored* 或 decodeSerializedFrames 解开。
 */
struct StoredFrame {
    double simTimeSec = 0.0;              ///< 仿真秒
    uint64_t seq = 0;                      ///< 入队序号，从 1 起。同一仿真秒用它分先后
    uint32_t flags = 0;                    ///< bit0 = 1 表示命令。命令会查出来，回放默认不重发
    std::string topic;                     ///< 主题名
    std::vector<unsigned char> payload;    ///< 主题载荷，不含帧头
};

/**
 * @brief 打开一场仿真记录并按主题、仿真时刻过滤。
 * @param topic 空字符串表示全部主题
 * @param tEndSec < 0 表示不设上限
 * 文件必须是仿真过程的 .srec。
 */
SIMRECORD_API bool queryEngineFile(const std::string &path, const std::string &topic, double tBeginSec,
                                   double tEndSec, std::vector<StoredFrame> *out, std::string *error);

/** @brief 主题必须是 simrecord/maneuver，否则返回 false，不改 *out 的保证由解码函数负责。 */
SIMRECORD_API bool decodeStoredManeuver(const StoredFrame &frame, ManeuverFact *out);
/** @brief 主题必须是 simrecord/detection。 */
SIMRECORD_API bool decodeStoredDetection(const StoredFrame &frame, DetectionFact *out);
/** @brief 主题必须是 simrecord/launch。 */
SIMRECORD_API bool decodeStoredLaunch(const StoredFrame &frame, LaunchFact *out);
/** @brief 主题必须是 simrecord/hit。 */
SIMRECORD_API bool decodeStoredHit(const StoredFrame &frame, HitFact *out);

/**
 * @brief 按仿真时刻查出帧，结果放在 *out，不重放到总线。
 * topic 为空字符串表示全部主题。时刻区间是闭区间。tEndSec < 0 表示不设上限。
 * 文件打不开、校验失败或 out 为空时返回 false，原因写进 error（error 可以是空指针）。
 */
SIMRECORD_API bool queryBySimTime(const std::string &path, const std::string &topic, double tBeginSec,
                                  double tEndSec, TimeOrder order, std::vector<StoredFrame> *out,
                                  std::string *error);
/**
 * @brief 一次按多个主题查。topics 为空表示全部主题。
 * 某个主题在文件里没有帧时，结果里就不出现它，不算失败。
 */
SIMRECORD_API bool queryBySimTime(const std::string &path, const std::vector<std::string> &topics,
                                  double tBeginSec, double tEndSec, TimeOrder order,
                                  std::vector<StoredFrame> *out, std::string *error);

/**
 * @brief 与 queryBySimTime 的过滤、排序相同，结果打成一段小端字节。
 *
 * 布局从字节 0 开始：
 *   u32 条数
 *   重复条数次：
 *     f64 仿真秒
 *     u64 序号
 *     u32 标志
 *     u32 主题字节数 + 主题原文
 *     u32 载荷字节数 + 载荷原文
 * 多字节整数低字节在前。主题和载荷按原始字节存放，不做字符编码转换。
 * topic 为空字符串表示全部主题。单条字符串或载荷超过 1MB 时，decodeSerializedFrames 会拒绝。
 */
SIMRECORD_API bool querySerializedBySimTime(const std::string &path, const std::string &topic,
                                            double tBeginSec, double tEndSec, TimeOrder order,
                                            std::vector<unsigned char> *out, std::string *error);
/** @brief 一次把多个主题序列化。topics 为空表示全部主题。布局与单个主题的重载相同。 */
SIMRECORD_API bool querySerializedBySimTime(const std::string &path,
                                            const std::vector<std::string> &topics, double tBeginSec,
                                            double tEndSec, TimeOrder order,
                                            std::vector<unsigned char> *out, std::string *error);

/**
 * @brief 把 querySerializedBySimTime 的字节解回帧。
 * 长度不够、后面还有多余字节、或某一条超过 1MB 时返回 false，并清空 *out。
 * out 为空指针时返回 false。
 */
SIMRECORD_API bool decodeSerializedFrames(const std::vector<unsigned char> &bytes,
                                          std::vector<StoredFrame> *out);

}  // namespace simrecord
