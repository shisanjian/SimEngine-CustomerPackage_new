#pragma once

/**
 * @file IRecordQuery.h
 * @brief 外部模块查询仿真过程记录。返回值就是总线上的那四种事实。
 *
 * 其它插件这样查（插件只打日志，不要自己再写一份记录）：
 *
 *   simfw::IPlugin *plugin = ctx->findPlugin("sample.record");
 *   if (!plugin) { ctx->logInfo("没有记录插件"); return; }
 *   void *raw = plugin->queryInterface(simrecord::kRecordQueryIid);
 *   simrecord::IRecordQuery *query = static_cast<simrecord::IRecordQuery *>(raw);
 *   if (!query) { return; }
 *   // tEndSec < 0 表示不设上限。下面取出这场已经记下的全部机动。
 *   const std::vector<simrecord::ManeuverFact> moves = query->maneuvers(0.0, -1.0);
 *   ctx->logInfo("机动条数=" + std::to_string(moves.size()));
 *
 * 这里查的是记录插件过滤之后留下的仿真事实。插件自己的日志不在里面。
 */

#include "simrecord/Export.h"
#include "simrecord/Facts.h"

#include <string>
#include <vector>

namespace simrecord {

/** @brief queryInterface 用的接口号。记录插件实现本接口。 */
static const char *kRecordQueryIid = "simrecord.IRecordQuery/1.0";

/**
 * @brief 按仿真时刻查询已经过滤并记下的事实。
 * tEndSec < 0 表示不设上限。时刻区间是闭区间。
 */
class IRecordQuery {
public:
    virtual ~IRecordQuery(void) {}

    /** @brief 已记录的机动。结构与总线上的 ManeuverFact 相同。 */
    virtual std::vector<ManeuverFact> maneuvers(double tBeginSec, double tEndSec) const = 0;
    /** @brief 已记录的探测。 */
    virtual std::vector<DetectionFact> detections(double tBeginSec, double tEndSec) const = 0;
    /** @brief 已记录的发射成功。 */
    virtual std::vector<LaunchFact> launches(double tBeginSec, double tEndSec) const = 0;
    /** @brief 已记录的命中。 */
    virtual std::vector<HitFact> hits(double tBeginSec, double tEndSec) const = 0;

    /** @brief 当前这场 .srec 的路径。还没打开文件时为空。 */
    virtual std::string recordFile(void) const = 0;
};

}  // namespace simrecord
