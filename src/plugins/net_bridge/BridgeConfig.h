#pragma once

/**
 * @file BridgeConfig.h
 * @brief 桥插件（net.bridge）配置：结构体 + 从 config/netbridge.json 加载。
 *
 * 配置文件位置（按顺序尝试）：
 *   1) <hostDir>/config/netbridge.json   ← 固定约定（与 plugins.json 同级）
 *   2) <hostDir>/netbridge.json          ← 兼容
 * 读不到就用内置默认值（不致命：桥照常起监听，日志里给提示）。
 *
 * 字段含义见下；未知字段会被忽略（便于将来加字段时新旧配置都能跑）。
 */

#include <simfw/MiniJson.h>

#include <string>
#include <vector>

namespace netbridge {

/** @brief 桥运行时配置（默认值=单机自测可直接跑）。 */
struct BridgeConfig {
    bool enabled = true;                       ///< false=不启动网络监听（插件仍在册、仍上报心跳）
    std::string listenHost = "0.0.0.0";        ///< 监听地址；"127.0.0.1" 只收本机
    int listenPort = 6100;                     ///< 监听端口（TCP 单端口，按 HELLO 分角色）
    std::string hostId = "M";                  ///< 本宿主 id：M 工作机 / S 热备机
    int maxClients = 8;                        ///< 同时在册客户端上限（超过的新连接直接拒）
    int helloTimeoutMs = 3000;                 ///< 建连后多久内必须收到 HELLO，否则断开
    int idleTimeoutMs = 10000;                 ///< 多久没收到任何帧即判死连接并断开
    int pingIntervalMs = 1000;                 ///< 主动 PING 间隔（探活）
    // 注：**"给谁发健康表、发哪一版"不再由本组件决定** —— 由 monitor.status 组好
    //     "按去向的健康表"（monitor/plugin_health_routed，带 targetRole）后，本组件只按
    //     连接角色原样转发。开关已迁到 config/monitor.json 的 emitToDisplay / emitToPeer /
    //     emitToPeerMonitor（含"给对端要滤掉 Peer* 行"的防回环裁剪）。
    std::vector<std::string> allowDisplayIds;  ///< 显控白名单；空=不校验
    bool logFrames = false;                    ///< true=每帧都打日志（调试用，默认只打关键事件）

    std::string configPath;                    ///< 实际读到的配置文件路径（未读到则空）
    bool fromFile = false;                     ///< 是否成功从文件加载

    /** @brief 显控 id 是否被允许（白名单为空则全放行）。 */
    bool displayAllowed(const std::string &id) const {
        if (allowDisplayIds.empty()) {
            return true;
        }
        for (std::size_t i = 0; i < allowDisplayIds.size(); ++i) {
            if (allowDisplayIds[i] == id) {
                return true;
            }
        }
        return false;
    }
};

/**
 * @brief 从 <hostDir>/config/netbridge.json 加载配置。
 *
 * @param hostDir 宿主目录（IPluginContext::hostDirectory()）
 * @param out     输出配置（先填默认值，再按文件覆盖）
 * @param err     失败/提示信息（读不到文件、字段越界等）
 * @return true=读到并解析成功；false=用默认值（err 说明原因）
 */
inline bool loadBridgeConfig(const std::string &hostDir, BridgeConfig *out, std::string *err) {
    if (!(out)) {
        if (err) {
            *err = "输出指针为空";
        }
        return false;
    }
    BridgeConfig cfg;   // 先拿一份默认值

    const char *rel[4] = {"/config/netbridge.json", "\\config\\netbridge.json",
                         "/netbridge.json", "\\netbridge.json"};
    simfw::json::Value root;
    std::string path;
    std::string parseErr;
    bool ok = false;
    for (std::size_t i = 0; i < sizeof(rel) / sizeof(rel[0]); ++i) {
        path = hostDir + rel[i];
        if (simfw::json::loadFile(path, &root, &parseErr)) {
            ok = true;
            break;
        }
    }
    if (!(ok)) {
        if (err) {
            *err = "未找到 netbridge.json（已用内置默认值：" + cfg.listenHost + ":" +
                   std::to_string(cfg.listenPort) + "）";
        }
        *out = cfg;
        return false;
    }
    if (!(root.isObj())) {
        if (err) {
            *err = "netbridge.json 根节点不是对象，已用内置默认值";
        }
        *out = cfg;
        return false;
    }

    // ---- 逐字段覆盖（类型不符则保持默认） ----
    const simfw::json::Value *v = nullptr;
    v = root.find("enabled");
    if ((v != nullptr) && (v->isBool())) {
        cfg.enabled = v->b;
    }
    v = root.find("listenHost");
    if ((v != nullptr) && (v->isStr()) && (!(v->str.empty()))) {
        cfg.listenHost = v->str;
    }
    v = root.find("hostId");
    if ((v != nullptr) && (v->isStr()) && (!(v->str.empty()))) {
        cfg.hostId = v->str;
    }
    v = root.find("listenPort");
    if ((v != nullptr) && (v->isNum())) {
        cfg.listenPort = static_cast<int>(v->asInt(cfg.listenPort));
    }
    v = root.find("maxClients");
    if ((v != nullptr) && (v->isNum())) {
        cfg.maxClients = static_cast<int>(v->asInt(cfg.maxClients));
    }
    v = root.find("helloTimeoutMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg.helloTimeoutMs = static_cast<int>(v->asInt(cfg.helloTimeoutMs));
    }
    v = root.find("idleTimeoutMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg.idleTimeoutMs = static_cast<int>(v->asInt(cfg.idleTimeoutMs));
    }
    v = root.find("pingIntervalMs");
    if ((v != nullptr) && (v->isNum())) {
        cfg.pingIntervalMs = static_cast<int>(v->asInt(cfg.pingIntervalMs));
    }
    v = root.find("logFrames");
    if ((v != nullptr) && (v->isBool())) {
        cfg.logFrames = v->b;
    }
    v = root.find("allowDisplayIds");
    if ((v != nullptr) && (v->isArr())) {
        cfg.allowDisplayIds = v->asStringList();
    }

    // ---- 越界纠正（错值退回默认并提示，不让配置把桥弄死） ----
    std::string warn;
    if ((cfg.listenPort <= 0) || (cfg.listenPort > 65535)) {
        warn += " listenPort 越界→6100;";
        cfg.listenPort = 6100;
    }
    if ((cfg.maxClients <= 0) || (cfg.maxClients > 64)) {
        warn += " maxClients 越界→8;";
        cfg.maxClients = 8;
    }
    if (cfg.helloTimeoutMs < 500) {
        warn += " helloTimeoutMs 过小→3000;";
        cfg.helloTimeoutMs = 3000;
    }
    if (cfg.idleTimeoutMs < cfg.helloTimeoutMs) {
        warn += " idleTimeoutMs 小于 helloTimeoutMs→3×helloTimeoutMs;";
        cfg.idleTimeoutMs = cfg.helloTimeoutMs * 3;
    }
    if (cfg.pingIntervalMs < 200) {
        warn += " pingIntervalMs 过小→1000;";
        cfg.pingIntervalMs = 1000;
    }

    cfg.configPath = path;
    cfg.fromFile = true;
    *out = cfg;
    if (err) {
        *err = warn.empty() ? std::string() : ("配置已纠正：" + warn);
    }
    return true;
}

}  // namespace netbridge
