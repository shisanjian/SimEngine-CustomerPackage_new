/**
 * @file LogContext.cpp
 * @brief 上下文采集实现：仿真时间/事件号用原子变量，模块名用互斥锁，线程状态用 tid 映射。
 *
 * MinGW clang + lld 在 DLL 中无法正确生成 thread_local 定义，
 * 因此用“线程 ID 字符串 → ThreadLogState”保存当前模块名/类别。
 * 状态集中在 simlogger.dll，宿主和插件看到的是同一份映射，而不是各 DLL 各一份 TLS。
 */

#include "simlogger/LogContext.h"  // 本类声明
#include "LogFormatter.h"          // currentThreadId()：映射表的键
#include "PathUtil.h"              // nowMilliseconds()：capture 填墙钟

#include <atomic>   // 仿真时间 bits、事件号：多线程读写无锁
#include <cstring>  // memcpy 把 double 和 uint64_t 互转（C++14 无 bit_cast）
#include <map>      // 线程状态表
#include <mutex>    // 保护 map 与 lastModule

namespace simlogger {
namespace {  // 线程状态只在本 cpp 内可见

/** 单个线程的日志绑定：模块名是否已设置、缺省类别。 */
struct ThreadLogState {
    std::string module;     // 当前绑定的模块全路径
    bool moduleSet;         // false 表示没有绑定，capture 应回退到引擎 lastModule，而不是用空串
    LogCategory category;   // 当前线程缺省类别
    /**
     * @brief 新建线程默认 SYSTEM、未设模块
     */
    ThreadLogState(void) : moduleSet(false), category(LogCategory::System) {}
};

std::mutex g_threadMu;                              // 保护下面这张表
std::map<std::string, ThreadLogState> g_threadState;  // 键是 currentThreadId() 字符串

/** @brief 读取本线程状态；若尚无条目，map[] 会插入默认 ThreadLogState。 */
ThreadLogState getThreadState(void) {
    std::lock_guard<std::mutex> lock(g_threadMu);
    return g_threadState[currentThreadId()];  // 按值返回拷贝，避免持锁外用引用
}

/** @brief 写回本线程状态。 */
void putThreadState(const ThreadLogState &state) {
    std::lock_guard<std::mutex> lock(g_threadMu);
    g_threadState[currentThreadId()] = state;
}

}  // namespace

/** Pimpl：仿真字段与引擎模块名。simTime 用 uint64_t 位型存储，因为 C++14 atomic<double> 不保证普遍可用。 */
class LogContext::Impl {
public:
    std::atomic<uint64_t> simTimeBits;  // 仿真秒的 IEEE754 位模式
    std::atomic<uint64_t> eventId;      // 当前事件号
    mutable std::mutex moduleMu;        // 保护 lastModule；const 的 lastModule() 也要加锁
    std::string lastModule;             // 引擎最近一次非空模块名

    /**
     * @brief 启动时仿真时间 0、事件号 0
     */
    Impl(void) : simTimeBits(0), eventId(0) {}

    /** @brief double → uint64_t 位拷贝，供 atomic store。 */
    static uint64_t packDouble(double value) {
        uint64_t bits = 0;
        if (sizeof(double) == sizeof(uint64_t)) {  // 正常 IEEE754 平台成立
            (void)std::memcpy(&bits, &value, sizeof(double));
        }
        return bits;
    }

    /** @brief uint64_t → double，供 atomic load 后还原仿真秒。 */
    static double unpackDouble(uint64_t bits) {
        double value = 0.0;
        if (sizeof(double) == sizeof(uint64_t)) {
            (void)std::memcpy(&value, &bits, sizeof(double));
        }
        return value;
    }
};

/**
 * @brief 堆上分配，析构成对 delete
 */
LogContext::LogContext(void) : impl_(new Impl()) {}

LogContext::~LogContext(void) {
    delete impl_;  // 释放原子与字符串
    impl_ = nullptr;  // 置空，防止二次析构误用
}

/** @brief 引擎在事件前后调用。module 为空时不覆盖 lastModule，避免把有效模块名冲掉。 */
void LogContext::updateSimulation(double simTime, uint64_t eventId, const std::string &module) {
    impl_->simTimeBits.store(Impl::packDouble(simTime));  // 无锁写仿真时间
    impl_->eventId.store(eventId);                        // 无锁写事件号
    if (!(module.empty())) {
        std::lock_guard<std::mutex> lock(impl_->moduleMu);
        impl_->lastModule = module;                       // 仅非空才更新
    }
}

void LogContext::setThreadModule(const std::string &module) {
    ThreadLogState state = getThreadState();  // 取出当前线程快照
    state.module = module;                    // 绑定模块名
    state.moduleSet = true;                   // 标记“已设置”，即使 module 是空串也视为显式清空意图
    putThreadState(state);                    // 写回映射表
}

std::string LogContext::threadModule(void) const {
    const ThreadLogState state = getThreadState();
    return state.moduleSet ? state.module : std::string();  // 未设置返回空，让 capture 走 lastModule
}

void LogContext::clearThreadModule(void) {
    ThreadLogState state = getThreadState();
    state.module.clear();                     // 清空名字
    state.moduleSet = false;                  // 真正取消绑定
    putThreadState(state);
}

void LogContext::setThreadCategory(LogCategory category) {
    ThreadLogState state = getThreadState();
    state.category = category;                // 只改类别，不动模块绑定
    putThreadState(state);
}

LogCategory LogContext::threadCategory(void) const {
    return getThreadState().category;
}

double LogContext::simTime(void) const {
    return Impl::unpackDouble(impl_->simTimeBits.load());  // 原子读后还原 double
}

uint64_t LogContext::eventId(void) const {
    return impl_->eventId.load();
}

std::string LogContext::lastModule(void) const {
    std::lock_guard<std::mutex> lock(impl_->moduleMu);
    return impl_->lastModule;                 // 返回拷贝，调用方不持锁
}

/** @brief 拼出完整 LogRecord。模块名优先级：显式覆盖 > 线程绑定 > 引擎 lastModule。 */
LogRecord LogContext::capture(LogLevel level, LogCategory category,
                              const std::string &message,
                              const std::string &moduleOverride) const {
    LogRecord record;                                      // 其余字段保持默认 0/空
    record.level = level;
    record.category = toString(category);                  // 落盘用字符串，不存枚举
    record.message = message;
    record.simTime = simTime();                            // 快照当前仿真秒
    record.eventId = eventId();                            // 快照当前事件号
    record.threadId = currentThreadId();                   // 提交线程
    record.timestamp = pathutil::nowMilliseconds();        // 墙钟毫秒
    const ThreadLogState tls = getThreadState();
    if (!(moduleOverride.empty())) {                         // 调用方显式传入模块名，优先级最高
        record.module = moduleOverride;
    } else if (tls.moduleSet) {                            // 其次：LogScope / setThreadModule
        record.module = tls.module;
    } else {                                               // 最后：引擎最近模块
        record.module = lastModule();
    }
    return record;
}

/** @brief 构造：先快照旧状态，再写入新模块名和类别。 */
LogScope::LogScope(const std::string &module, LogCategory category)
    : prevModule_(),
      prevCategory_(LogCategory::System),
      prevModuleSet_(false) {
    ThreadLogState prev = getThreadState();  // 进入前的状态，析构时原样恢复
    prevModule_ = prev.module;
    prevCategory_ = prev.category;
    prevModuleSet_ = prev.moduleSet;
    prev.module = module;                    // 本作用域模块
    prev.moduleSet = true;                   // 作用域内视为已绑定
    prev.category = category;
    putThreadState(prev);
}

/** @brief 析构：无论是否异常退出，都把线程状态滚回构造前。 */
LogScope::~LogScope(void) {
    ThreadLogState state = getThreadState();
    state.module = prevModule_;
    state.category = prevCategory_;
    state.moduleSet = prevModuleSet_;
    putThreadState(state);
}

}  // namespace simlogger
