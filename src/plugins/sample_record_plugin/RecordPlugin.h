#pragma once

/**
 * @file RecordPlugin.h
 * @brief 外部记录插件：订阅模型发出的仿真事实，过滤后写入 .srec，并供其它插件查询。
 *
 * 模型不直接写文件。它们 publishFact，主题是：
 *   simrecord/maneuver、simrecord/detection、simrecord/launch、simrecord/hit
 * 本插件是这些主题的订阅者。过滤规则见 RecordPlugin.cpp 的 accept*。
 *
 * 不记录插件自己的数据。StateEvent、EchoAck 只用来知道仿真结束并写日志。
 * 查询接口是 IRecordQuery，返回的就是上面四种结构体。
 */

#include "simfw/EventBus.h"
#include "simfw/IPlugin.h"

#include "simapi/BusEvents.h"
#include "simapi/monitor_api.h"
#include "simrecord/Facts.h"
#include "simrecord/IRecordQuery.h"

#include <mutex>
#include <string>
#include <vector>

namespace sample {

class RecordPlugin : public simfw::IPlugin, public simrecord::IRecordQuery {
public:
    RecordPlugin(void);
    virtual ~RecordPlugin(void);

    virtual const char *id(void) const override { return "sample.record"; }
    virtual simfw::PluginState state(void) const override { return state_; }

    virtual simfw::Result onLoad(simfw::IPluginContext &ctx) override;
    virtual simfw::Result onInit(void) override;
    virtual simfw::Result onStart(void) override;
    virtual simfw::Result onStop(void) override;
    virtual simfw::Result onUnload(void) override;
    virtual void *queryInterface(const char *iid) override;

    virtual std::vector<simrecord::ManeuverFact> maneuvers(double tBeginSec, double tEndSec) const override;
    virtual std::vector<simrecord::DetectionFact> detections(double tBeginSec, double tEndSec) const override;
    virtual std::vector<simrecord::LaunchFact> launches(double tBeginSec, double tEndSec) const override;
    virtual std::vector<simrecord::HitFact> hits(double tBeginSec, double tEndSec) const override;
    virtual std::string recordFile(void) const override;

private:
    /** @brief 仿真结束或宿主停止时封上本插件打开的记录文件。 */
    void seal(void);
    /** @brief 把内存里的条数打到日志，并对照已经封口的文件再解一次。 */
    void logQueryExample(void);

    void onManeuver(const simrecord::ManeuverFact &fact);
    void onDetection(const simrecord::DetectionFact &fact);
    void onLaunch(const simrecord::LaunchFact &fact);
    void onHit(const simrecord::HitFact &fact);
    void onEngineState(const simapi::StateEvent &ev);

    simfw::IPluginContext *ctx_;
    simfw::PluginState state_;
    bool ownsFile_;                 /**< true：文件是本插件 start 的，结束时由本插件 stop */
    std::string recordFile_;
    simfw::EventBus::Handle subManeuver_;
    simfw::EventBus::Handle subDetection_;
    simfw::EventBus::Handle subLaunch_;
    simfw::EventBus::Handle subHit_;
    simfw::EventBus::Handle subState_;
    simapi::PluginHeartbeatSender healthBeat_; /**< 状态监控心跳，id=sample.record */

    mutable std::mutex mu_;         /**< 保护下面四份已记下的事实。总线线程写，查询线程读 */
    std::vector<simrecord::ManeuverFact> maneuvers_;
    std::vector<simrecord::DetectionFact> detections_;
    std::vector<simrecord::LaunchFact> launches_;
    std::vector<simrecord::HitFact> hits_;
};

}  // namespace sample
