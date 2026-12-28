/**
 * @file ReplayService.cpp
 * @brief 回放请求走自己的 EventBus。仿真线程和录制写线程都不参与重发。
 */

#include "simrecord/ReplayService.h"

#include "simrecord/ReplaySession.h"

#include <mutex>

namespace simrecord {

class ReplayService::Impl {
public:
    Impl(void) : session() {}

    simfw::EventBus bus;          // 只给回放监听器。录制器不要 attach 到这里
    ReplaySession session;        // 一场回放
    std::mutex mu;                // 保护 lastError 和 open/play 的先后
    std::string lastError;
};

ReplayService::ReplayService(void) : impl_(new Impl()) {}

ReplayService::~ReplayService(void) {
    stop();
    delete impl_;
    impl_ = nullptr;
}

ReplayService &ReplayService::instance(void) {
    // 不能用函数内静态对象。进程退出时动态库卸载会跑析构，析构里 join 总线线程会卡住。
    static ReplayService *service = new ReplayService();
    return *service;
}

simfw::EventBus &ReplayService::bus(void) { return impl_->bus; }

bool ReplayService::request(const std::string &recordFile, double scale, double fromSimTimeSec) {
    stop();                                          // 先结束上一场，避免两条回放线程叠在一起
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!(impl_->session.open(recordFile))) {
        impl_->lastError = impl_->session.lastError();
        return false;
    }
    impl_->session.bind(impl_->bus);                 // 重发不到仿真那条总线
    impl_->session.setScale(scale);
    impl_->session.setAllowCommands(false);          // 这个入口不重发退出和建删模块
    if ((fromSimTimeSec >= 0.0) && (!(impl_->session.seek(fromSimTimeSec)))) {
        impl_->lastError = impl_->session.lastError();
        return false;
    }
    if (!(impl_->session.play())) {
        impl_->lastError = impl_->session.lastError();
        return false;
    }
    impl_->lastError.clear();
    return true;
}

void ReplayService::stop(void) { impl_->session.stop(); }

void ReplayService::wait(void) { impl_->session.wait(); }

bool ReplayService::playing(void) const { return impl_->session.playing(); }

int ReplayService::published(void) const { return impl_->session.published(); }

std::string ReplayService::lastError(void) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->lastError;
}

}  // namespace simrecord
