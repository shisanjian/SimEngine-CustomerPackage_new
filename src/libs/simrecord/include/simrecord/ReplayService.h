#pragma once

/**
 * @file ReplayService.h
 * @brief 进程内的回放请求入口。自带一条事件总线，和仿真总线、录制订阅分开。
 *
 * 仿真跑着的时候也可以 request。重发只出现在 bus() 上，
 * 不会进入 OMNeT，也不会因为录制器订的是另一条总线而被写进当前记录文件。
 *
 * 监听回放结果时订阅 bus()，不要订阅宿主的 PluginManager 总线。
 */

#include "simrecord/Export.h"
#include "simfw/EventBus.h"

#include <string>

namespace simrecord {

/** @brief 回放请求。同一时间只放一场；再次 request 会先停掉上一场。 */
class SIMRECORD_API ReplayService {
public:
    static ReplayService &instance(void);

    /** @brief 回放专用总线。仿真插件的监听器不在这条线上。 */
    simfw::EventBus &bus(void);

    /**
     * @brief 打开记录文件并在回放线程上重发。
     * @param scale <=0 尽快；>0 时墙钟秒 = 仿真秒 / scale
     * @param fromSimTimeSec <0 从文件开头；>=0 从该仿真秒开始
     * 命令帧一律不重发，避免退出、建删模块打到别的监听器上。
     */
    bool request(const std::string &recordFile, double scale, double fromSimTimeSec);

    void stop(void);   ///< 中途结束当前回放
    void wait(void);   ///< 等到这一场放完

    bool playing(void) const;
    int published(void) const;
    std::string lastError(void) const;

private:
    ReplayService(void);
    ~ReplayService(void);
    ReplayService(const ReplayService &);
    ReplayService &operator=(const ReplayService &);

    class Impl;
    Impl *impl_;
};

}  // namespace simrecord
