#pragma once

/**
 * @file ModuleEvents.h
 * @brief 运行中增删 NED 模块的总线消息（插件 → simengine.core → 回执）。
 *
 * 查询请走 ISimulationControl::listModules / getModuleInfo / moduleExists（建议先 pause）。
 * 创建/删除：createModule / deleteModule 或本文件总线消息，均为异步入队，下一帧 flush。
 * 向已有模块传数据：injectData 或 InjectDataEvent，同样入队后由仿真线程投递。
 * 调用方不必 pause、不必自建线程；内部由仿真线程 flush，总线工作线程派发回执。
 */

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace simapi {

/**
 * @brief 模块操作种类。写进记录文件占 1 字节，数值只追加、不重排。
 */
enum class ModuleOp : std::uint8_t {
    Create = 0,  /**< 创建 */
    Delete = 1   /**< 删除 */
};

/**
 * @brief 模块操作失败类别。自由文本放在 ModuleOpResultEvent.detail。
 * 写进记录文件占 1 字节，数值只追加、不重排。
 */
enum class ModuleOpError : std::uint8_t {
    None = 0,                /**< 成功（原 message = "ok"） */
    SimulationNotReady = 1,  /**< simulation not ready */
    ParentNotFound = 2,      /**< parent module not found */
    NedTypeNotFound = 3,     /**< NED type not found */
    ModuleNotFound = 4,      /**< module not found */
    DeleteNetworkRoot = 5,   /**< cannot delete network root */
    EngineException = 6      /**< OMNeT 运行时异常，原文见 detail */
};

/** @brief 请求动态创建子模块。主题：simengine/create_module */
struct CreateModuleEvent {
    std::string parentPath;  ///< 父模块全路径；空=网络根
    std::string nedType;     ///< NED 类型，如 simengine.tests.DummySimple
    std::string instanceName; ///< 实例名；空则自动 dyn_N
    std::map<std::string, std::string> params; ///< 在 finalizeParameters 前写入的 NED 参数

    CreateModuleEvent(void) {}

    static const char *topic(void) { return "simengine/create_module"; }
};

/**
 * @brief 总线版 injectData。主题：simengine/inject_data
 *
 * 与 ISimulationControl::injectAt / injectData 成对：这条带字段，injectAt 只有名字。
 * simengine.core 订阅后转调 injectData。typeId 为 0 时用 fields；
 * typeId 非 0 时用 bytes，转成二进制 injectData。
 *
 * 外部插件示例：
 * @code
 * simapi::InjectDataEvent ev;
 * ev.modulePath = "EmptyNetwork.commander";
 * ev.msgName = "pluginSteer";
 * ev.fields["headingDegDelta"] = "30";
 * ev.simTimeSec = engine->simTimeSec();
 * ctx->eventBus().publish(ev);
 * @endcode
 */
struct InjectDataEvent {
    std::string modulePath;  ///< 目标模块全路径；平台外壳会投到 core
    std::string msgName;     ///< 报文名字，日志用
    std::map<std::string, std::string> fields;  ///< typeId 为 0 时的键值，数字也写成字符串
    std::uint32_t typeId;    ///< 0=字符串键值；非 0=二进制，对应 SteerBlob.h 里的编号
    std::vector<std::uint8_t> bytes;  ///< typeId 非 0 时的结构体字节
    double simTimeSec;       ///< 到达仿真时刻；早于当前时刻则改到现在

    InjectDataEvent(void) : typeId(0), simTimeSec(0.0) {}

    /** @brief 把结构体拷进 bytes，并记下类型编号。data 为空或 size 为 0 时 bytes 为空。 */
    void setPayload(std::uint32_t id, const void *data, std::size_t size) {
        typeId = id;
        bytes.clear();
        if ((data) && (size > 0)) {
            const unsigned char *raw = static_cast<const unsigned char *>(data);
            bytes.assign(raw, raw + size);
        }
    }

    static const char *topic(void) { return "simengine/inject_data"; }
};

/** @brief 请求删除模块（递归子模块）。主题：simengine/delete_module */
struct DeleteModuleEvent {
    std::string modulePath;  ///< 要删的模块全路径，不能是网络根

    DeleteModuleEvent(void) {}
    explicit DeleteModuleEvent(std::string path) : modulePath(std::move(path)) {}

    static const char *topic(void) { return "simengine/delete_module"; }
};

/**
 * @brief 创建/删除结果。主题：simengine/module_op_result
 *
 * ok 与 error==None 同时为真或同时为假。成功时 detail 为空串。
 * 创建成功时 modulePath 为新模块全路径。
 */
struct ModuleOpResultEvent {
    bool ok;                  ///< 成功与否，等价于 error == None
    ModuleOp op;              ///< 操作种类
    ModuleOpError error;      ///< 失败类别；成功时为 None
    std::string modulePath;   ///< 目标/新模块路径
    std::string detail;       ///< 失败原文；成功时为空串

    ModuleOpResultEvent(void) : ok(false), op(ModuleOp::Create), error(ModuleOpError::None) {}
    ModuleOpResultEvent(bool o, ModuleOp operation, ModuleOpError err, std::string path,
                        std::string det)
        : ok(o), op(operation), error(err), modulePath(std::move(path)), detail(std::move(det)) {}

    static const char *topic(void) { return "simengine/module_op_result"; }
};

}  // namespace simapi
