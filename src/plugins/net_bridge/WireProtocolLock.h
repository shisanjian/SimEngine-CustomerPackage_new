#pragma once

/**
 * @file WireProtocolLock.h
 * @brief 枚举序号锁 + 线 ↔ 框架映射【转发壳】—— 实现在公共头 simapi/link_wire_map.h。
 *
 * 迁移原因：映射与 static_assert 锁不只是桥要用 —— monitor.status 的内建出向链路
 * 同样需要 toWire()/fromWire()（否则它得把 kind/state/reason 的映射再抄一份，抄错就是
 * 静默错位）。故与 link_wire.h 一起提升为公共契约头，放 src/include/simapi。
 *
 * 本壳把 simapi::wire 映射为 netbridge::wire，使 net.bridge 的历史调用点
 * （NetBridgePlugin.h 的 `#include "WireProtocolLock.h"` 与 `wire::toWire/fromWire`）
 * 与 tools/external_sim/wire_golden.cpp 零改动继续可用。
 *
 * 新代码请直接：#include <simapi/link_wire_map.h>
 */

#include <simapi/link_wire_map.h>

namespace netbridge {

/** @brief 兼容别名：netbridge::wire 即 simapi::wire（同一名字空间，非副本）。 */
namespace wire = simapi::wire;

}  // namespace netbridge
