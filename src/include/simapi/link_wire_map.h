#pragma once

/**
 * @file link_wire_map.h
 * @brief 线格式 ↔ 框架枚举的**双向映射 + 编译期序号锁**（公共契约层，simapi）。
 *
 * 归属：与 link_wire.h 同属公共线协议层（src/include/simapi）。使用者：
 *   - net.bridge     ：收方向 fromWire(Table) 进总线，发方向 toWire(表) 出网络；
 *   - monitor.status ：内建出向链路（LinkOut），toWire 发网络 / fromWire 进总线。
 *
 * 为什么需要：报文里 kind/state/reason 都是整数。一旦有人调整
 * simapi::PluginHealthObjKind / simfw::PluginState / simapi::PluginHealthReason
 * 的枚举顺序（哪怕只是插入一项），线与 Python 侧就会静默错位 ——
 * 这里用 static_assert 把错误提前到编译期。
 *
 * 本头文件会引入 simapi / simfw 依赖（link_wire.h 本身保持无依赖，便于单独编译
 * 做跨语言黄金向量校验：tools/external_sim/wire_golden.cpp）。
 */

#include "link_wire.h"

#include <simapi/monitor_api.h>
#include <simfw/Types.h>

namespace simapi {
namespace wire {

// --- kind：PluginHealthObjKind 序号锁定 -------------------------------------
static_assert(static_cast<int>(simapi::PluginHealthObjKind::Plugin) == 0,
              "线格式 v1 约定 kind: Plugin=0，枚举变了必须同步升级线格式版本");
static_assert(static_cast<int>(simapi::PluginHealthObjKind::Display) == 1,
              "线格式 v1 约定 kind: Display=1");
static_assert(static_cast<int>(simapi::PluginHealthObjKind::PeerHost) == 2,
              "线格式 v1 约定 kind: PeerHost=2");
static_assert(static_cast<int>(simapi::PluginHealthObjKind::PeerPlugin) == 3,
              "线格式 v1 约定 kind: PeerPlugin=3");
static_assert(static_cast<int>(simapi::PluginHealthObjKind::PeerDisplay) == 4,
              "线格式 v1 约定 kind: PeerDisplay=4");

// --- state：PluginState 序号锁定 -------------------------------------------
static_assert(static_cast<int>(simfw::PluginState::Discovered) == 0,
              "线格式 v1 约定 state: Discovered=0");
static_assert(static_cast<int>(simfw::PluginState::Checked) == 1,
              "线格式 v1 约定 state: Checked=1");
static_assert(static_cast<int>(simfw::PluginState::Loaded) == 2,
              "线格式 v1 约定 state: Loaded=2");
static_assert(static_cast<int>(simfw::PluginState::Initialized) == 3,
              "线格式 v1 约定 state: Initialized=3");
static_assert(static_cast<int>(simfw::PluginState::Running) == 4,
              "线格式 v1 约定 state: Running=4");
static_assert(static_cast<int>(simfw::PluginState::Stopped) == 5,
              "线格式 v1 约定 state: Stopped=5");
static_assert(static_cast<int>(simfw::PluginState::Faulted) == 6,
              "线格式 v1 约定 state: Faulted=6");

// --- reason：PluginHealthReason 序号锁定 -----------------------------------
static_assert(static_cast<int>(simapi::PluginHealthReason::Online) == 0,
              "线格式 v1 约定 reason: Online=0");
static_assert(static_cast<int>(simapi::PluginHealthReason::NormalStop) == 1,
              "线格式 v1 约定 reason: NormalStop=1");
static_assert(static_cast<int>(simapi::PluginHealthReason::Faulted) == 2,
              "线格式 v1 约定 reason: Faulted=2");
static_assert(static_cast<int>(simapi::PluginHealthReason::HeartbeatTimeout) == 3,
              "线格式 v1 约定 reason: HeartbeatTimeout=3");
static_assert(static_cast<int>(simapi::PluginHealthReason::NeverSeen) == 4,
              "线格式 v1 约定 reason: NeverSeen=4");
static_assert(static_cast<int>(simapi::PluginHealthReason::PeerTableTimeout) == 5,
              "线格式 v1 约定 reason: PeerTableTimeout=5");

// --- 映射：框架枚举 → 线（发方向） -----------------------------------------

/** @brief 类别 → 线序号。 */
inline uint32_t toWire(simapi::PluginHealthObjKind k) { return static_cast<uint32_t>(k); }
/** @brief 状态 → 线序号。 */
inline uint32_t toWire(simfw::PluginState s) { return static_cast<uint32_t>(s); }
/** @brief 结论 → 线序号。 */
inline uint32_t toWire(simapi::PluginHealthReason r) { return static_cast<uint32_t>(r); }

/** @brief 把框架的健康表整行搬进线结构。 */
inline Row toWire(const simapi::PluginHealthRow &in) {
    return Row(toWire(in.kind), in.objId, in.online ? 1U : 0U, toWire(in.state),
               toWire(in.reason), in.lastSeenAgeMs);
}

/** @brief 把框架的健康表整表搬进线结构。 */
inline Table toWire(const simapi::PluginHealthTable &in) {
    Table out;
    out.tableSeq = in.tableSeq;
    out.tableWallMs = in.tableWallMs;
    out.fromHostId = in.fromHostId;
    out.rows.reserve(in.rows.size());
    for (size_t i = 0; i < in.rows.size(); ++i) {
        out.rows.push_back(toWire(in.rows[i]));
    }
    return out;
}

// --- 映射：线 → 框架枚举（收方向；未知序号一律按最保守值处理） -------------

/** @brief 线序号 → 类别（未知 → Plugin）。 */
inline simapi::PluginHealthObjKind objKindFromWire(uint32_t v) {
    switch (v) {
    case 0: return simapi::PluginHealthObjKind::Plugin;
    case 1: return simapi::PluginHealthObjKind::Display;
    case 2: return simapi::PluginHealthObjKind::PeerHost;
    case 3: return simapi::PluginHealthObjKind::PeerPlugin;
    case 4: return simapi::PluginHealthObjKind::PeerDisplay;
    default: return simapi::PluginHealthObjKind::Plugin;
    }
}

/** @brief 线序号 → 状态（未知 → Discovered）。 */
inline simfw::PluginState stateFromWire(uint32_t v) {
    return (v <= 6) ? static_cast<simfw::PluginState>(v) : simfw::PluginState::Discovered;
}

/** @brief 线序号 → 结论（未知 → Faulted：宁可报错也不误报在线）。 */
inline simapi::PluginHealthReason reasonFromWire(uint32_t v) {
    return (v <= 5) ? static_cast<simapi::PluginHealthReason>(v)
                    : simapi::PluginHealthReason::Faulted;
}

/** @brief 把线结构整表搬回框架结构。 */
inline simapi::PluginHealthTable fromWire(const Table &in) {
    simapi::PluginHealthTable out;
    out.fromHostId = in.fromHostId;
    out.tableSeq = in.tableSeq;
    out.tableWallMs = in.tableWallMs;
    out.rows.reserve(in.rows.size());
    for (size_t i = 0; i < in.rows.size(); ++i) {
        const Row &r = in.rows[i];
        out.rows.push_back(simapi::PluginHealthRow(
            r.objId, objKindFromWire(r.kind), r.online != 0, stateFromWire(r.state),
            reasonFromWire(r.reason), r.lastSeenAgeMs));
    }
    return out;
}

}  // namespace wire
}  // namespace simapi
