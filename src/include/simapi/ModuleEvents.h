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

/** @brief 请求动态创建子模块。主题：simengine/create_module */
struct CreateModuleEvent {
    std::string parentPath;  ///< 父模块全路径；空=网络根
    std::string nedType;     ///< NED 类型，如 simengine.tests.DummySimple
    std::string instanceName; ///< 实例名；空则自动 dyn_N
    std::map<std::string, std::string> params; ///< 在 finalizeParameters 前写入的 NED 参数

    CreateModuleEvent() {}

    static const char *topic() { return "simengine/create_module"; }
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

    InjectDataEvent() : typeId(0), simTimeSec(0.0) {}

    /** @brief 把结构体拷进 bytes，并记下类型编号。data 为空或 size 为 0 时 bytes 为空。 */
    void setPayload(std::uint32_t id, const void *data, std::size_t size) {
        typeId = id;
        bytes.clear();
        if (data && size > 0) {
            const unsigned char *raw = static_cast<const unsigned char *>(data);
            bytes.assign(raw, raw + size);
        }
    }

    static const char *topic() { return "simengine/inject_data"; }
};

/** @brief 请求删除模块（递归子模块）。主题：simengine/delete_module */
struct DeleteModuleEvent {
    std::string modulePath;  ///< 要删的模块全路径，不能是网络根

    DeleteModuleEvent() {}
    explicit DeleteModuleEvent(std::string path) : modulePath(std::move(path)) {}

    static const char *topic() { return "simengine/delete_module"; }
};

/**
 * @brief 创建/删除结果。主题：simengine/module_op_result
 *
 * ok=true 且 op=create 时 modulePath 为新模块全路径。
 */
struct ModuleOpResultEvent {
    bool ok;
    std::string op;          ///< "create" 或 "delete"
    std::string modulePath;  ///< 目标/新模块路径
    std::string message;     ///< 失败原因或 "ok"

    ModuleOpResultEvent() : ok(false) {}
    ModuleOpResultEvent(bool o, std::string operation, std::string path, std::string msg)
        : ok(o), op(std::move(operation)), modulePath(std::move(path)), message(std::move(msg)) {}

    static const char *topic() { return "simengine/module_op_result"; }
};

}  // namespace simapi
