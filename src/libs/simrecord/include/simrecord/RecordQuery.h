#pragma once

/**
 * @file RecordQuery.h
 * @brief 从已经封口的仿真记录文件里查出帧，并解出机动、探测、发射、命中。
 *
 * 这是仿真引擎自己的 .srec。插件数据用 PluginDataStore，不能拿这个函数去读。
 */

#include "simrecord/Export.h"
#include "simrecord/Facts.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simrecord {

/** @brief 记录文件里的一帧。payload 是该主题编码后的字节。 */
struct StoredFrame {
    double simTimeSec = 0.0;
    uint64_t seq = 0;
    uint32_t flags = 0;
    std::string topic;
    std::vector<unsigned char> payload;
};

/**
 * @brief 打开一场仿真记录并按主题、仿真时刻过滤。
 * @param topic 空字符串表示全部主题
 * @param tEndSec < 0 表示不设上限
 * 文件必须是引擎的 .srec。插件的 .plg 会失败。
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

}  // namespace simrecord
