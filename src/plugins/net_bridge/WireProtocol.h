#pragma once

/**
 * @file WireProtocol.h
 * @brief 线格式层【转发壳】—— 实现在公共头 simapi/link_wire.h（**已迁出本目录**）。
 *
 * 迁移原因：线格式是**跨组件的公共契约**，现在有两个使用者 ——
 *   - net.bridge     ：TCP 服务端（接入显控 / 对端热备 / 对端监测软件）；
 *   - monitor.status ：内建出向链路（主动连对端监测软件并上报健康表）。
 * 而 simengine_add_plugin 只把插件自身目录加入 include 路径，故协议头必须放
 * src/include/simapi（两个插件都已 link simapi）。
 *
 * 本壳只做一件事：把 simapi::wire 用 namespace 别名映射成 netbridge::wire，
 * 使 net.bridge 的历史调用点（WireServer.cpp / NetBridgePlugin.h/.cpp）与
 * tools/external_sim/wire_golden.cpp **零改动**继续可用。
 *
 * 新代码（尤其 monitor.status 侧）请直接：
 *     #include <simapi/link_wire.h>
 *     simapi::wire::encodeTable(...)
 *
 * 注意：wire_golden.cpp 走路径 "net_bridge/WireProtocol.h"，其“纯线格式档”的编译命令
 *       需要同时给 -I src/plugins 与 -I src/include（见该文件顶部用法说明）。
 */

#include <simapi/link_wire.h>

namespace netbridge {

/** @brief 兼容别名：netbridge::wire 即 simapi::wire（同一名字空间，非副本）。 */
namespace wire = simapi::wire;

}  // namespace netbridge

