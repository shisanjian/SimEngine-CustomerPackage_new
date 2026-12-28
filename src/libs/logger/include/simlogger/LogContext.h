#pragma once  // 防止本头文件被同一编译单元重复包含

/**
 * @file LogContext.h
 * @brief 日志上下文采集：墙钟、仿真时间、事件号、模块名、线程 ID。
 *
 * 仿真线程在执行事件前后调用 updateSimulation()，把 simTime/eventId/module 写进本对象。
 * 插件/模型可用 LogScope（RAII）设置当前模块名与缺省类别。
 *
 * 线程局部状态保存在 simlogger.dll 内的“线程 ID → 状态”映射中，
 * 而不是 C++ thread_local：MinGW clang+lld 在 DLL 里无法正确生成 thread_local 定义，
 * 且若每插件 DLL 各有一份 TLS，宿主设置的模块名插件看不到。
 */

#include "simlogger/Export.h"     // SIMLOGGER_API：跨 DLL 导出
#include "simlogger/LogLevel.h"   // LogCategory：LogScope 缺省类别
#include "simlogger/LogRecord.h"  // capture() 的返回类型

#include <cstdint>  // uint64_t 事件号
#include <string>   // 模块名

namespace simlogger {

/**
 * @brief RAII：在当前线程绑定模块名与缺省类别，析构时恢复进入前的值。
 *
 * 示例：LogScope scope("Aircraft01.Radar", LogCategory::Model);
 * 作用域内 SIM_INFO() 会自动带上 module=Aircraft01.Radar。
 * 禁止拷贝，避免两次析构把别人的状态还原错。
 */
class SIMLOGGER_API LogScope {
public:
    /**
     * @brief module：本作用域的模块全路径；category：本作用域缺省类别（默认 Model）
     */
    explicit LogScope(const std::string &module,
                      LogCategory category = LogCategory::Model);
    /**
     * @brief 析构时把线程状态恢复成构造前的快照
     */
    ~LogScope(void);

    /**
     * @brief 禁止拷贝：RAII 只能有一个所有者
     */
    LogScope(const LogScope &) = delete;
    /**
     * @brief 禁止赋值，理由同上
     */
    LogScope &operator=(const LogScope &) = delete;

private:
    std::string prevModule_;      // 进入作用域前的模块名，析构时写回
    LogCategory prevCategory_;    // 进入作用域前的类别
    bool prevModuleSet_;          // 进入前是否已经设置过模块名（false 表示应清空，而不是写成空串）
};

/**
 * @brief 进程内共享的上下文采集器，由 SimLogger 单例持有一份。
 * 仿真引擎写仿真字段，业务线程读；capture() 把当前快照填进 LogRecord。
 */
class SIMLOGGER_API LogContext {
public:
    /**
     * @brief 分配 Impl（原子仿真时间 + 模块名互斥锁）
     */
    LogContext(void);
    /**
     * @brief 释放 Impl
     */
    ~LogContext(void);

    /**
     * @brief 由仿真引擎在事件执行前后更新。
     * @param simTime 仿真秒
     * @param eventId OMNeT 事件号或总线事件序号
     * @param module 当前模块全路径，可空（空则不覆盖上次模块名）
     */
    void updateSimulation(double simTime, uint64_t eventId,
                          const std::string &module = std::string());

    /** @brief 绑定当前线程的模块名（插件/模型手动指定时使用）。 */
    void setThreadModule(const std::string &module);
    /**
     * @brief 未设置时返回空串
     */
    std::string threadModule(void) const;
    /**
     * @brief 清除“已设置”标记，后续 capture 回退到 lastModule
     */
    void clearThreadModule(void);

    /**
     * @brief 绑定当前线程缺省类别
     */
    void setThreadCategory(LogCategory category);
    /**
     * @brief 读取当前线程缺省类别
     */
    LogCategory threadCategory(void) const;

    /**
     * @brief 最近一次 updateSimulation 的仿真秒
     */
    double simTime(void) const;
    /**
     * @brief 最近一次事件号
     */
    uint64_t eventId(void) const;
    /**
     * @brief 引擎写入的最近模块名（非线程绑定）
     */
    std::string lastModule(void) const;

    /**
     * @brief 根据当前上下文生成完整 LogRecord。
     * @param moduleOverride 非空则优先于线程模块名和引擎 lastModule
     */
    LogRecord capture(LogLevel level, LogCategory category,
                      const std::string &message,
                      const std::string &moduleOverride = std::string()) const;

private:
    /**
     * @brief 禁止拷贝
     */
    LogContext(const LogContext &);
    /**
     * @brief 禁止赋值：全局只应有一份上下文
     */
    LogContext &operator=(const LogContext &);

    class Impl;   // 实现细节藏在 cpp，头文件不暴露 atomic/mutex，减少包含污染
    Impl *impl_;  // 堆上实现体；不用 unique_ptr 是为了 Imp 在 dll 边界上更简单
};

}  // namespace simlogger
