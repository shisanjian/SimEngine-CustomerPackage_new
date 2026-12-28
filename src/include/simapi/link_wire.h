#pragma once

/**
 * @file link_wire.h
 * @brief 外部链路线格式层（C++ 侧公共契约）—— 与 tools/external_sim/ddslike.py 逐字节对偶。
 *
 * 归属：**公共协议头**（src/include/simapi，整仓可依赖），使用者有三处：
 *   ① net.bridge        —— TCP 服务端：接入显控 / 对端热备 / 对端监测软件，
 *                          并把上行帧翻译成总线事件（simfw/display_beat、simfw/peer_health_table）；
 *   ② monitor.status    —— 内建出向链路（linkout）：作为客户端主动连对端监测软件并上报健康表；
 *   ③ wire_golden.cpp   —— 与 Python 侧 selftest_codec.py 做逐字节黄金向量校验。
 *
 * 兼容：src/plugins/net_bridge/WireProtocol.h 是本头的转发壳（保留 netbridge::wire 名字空间），
 *       历史调用点无需改动；新的跨组件调用点请直接用 simapi::wire。
 *
 * 线格式 v1（小端，等价 CDR_LE），完整规范见 doc/状态监控-外部对接模拟件.md：
 *
 *   帧 = 16 字节定长头 + body
 *     0  u32 magic     0x424D4953 ('S','I','M','B')
 *     4  u16 version   = 1
 *     6  u16 flags     bit0=1 表示小端（恒 1）
 *     8  u16 msgType   见 MsgType
 *     10 u16 reserved  = 0
 *     12 u32 bodyLen   body 字节数（不含头）
 *
 *   body 约定：定长字段在前、变长区在尾；字符串为 CDR 风格
 *              （u32 len 含结尾 NUL + 字节 + NUL，空串 len=1）；不插额外填充。
 *     1 HELLO        [0]role u32 [4]protoVer u32 | name
 *     8 HELLO_ACK    [0]code u32 [4]sessionId u32 | info
 *     5 BYE          [0]reason u32 | note
 *     6 PING / 7 PONG (空 body)
 *     0x8001 ERROR   [0]code u32 | message
 *     2 DISPLAY_BEAT [0]seq u64 [8]wallMs u64 [16]flags u32 | displayId
 *     3 PEER_TABLE / 4 HEALTH_TABLE（同布局）
 *        [0]tableSeq u64 [8]tableWallMs u64 [16]rowCount u32
 *        [20+24*i] 行 i：kind u32 / online u32 / state u32 / reason u32 / lastSeenAgeMs u64
 *        [20+24*n] 变长区：n 个 objId，然后 fromHostId
 *
 * 本头文件**不依赖 simapi/simfw**（便于单独编译做跨语言黄金向量校验）；
 * 与框架枚举的序号锁定放在 net_bridge/WireProtocolLock.h（它引用本头做 static_assert）。
 *
 * 安全阀：bodyLen <= 1 MiB；rowCount <= 4096；单字符串 <= 4096 字节。
 */

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace simapi {
namespace wire {

// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------

constexpr uint32_t kMagic = 0x424D4953U;      ///< 'S','I','M','B'
constexpr uint16_t kVersion = 1;
constexpr size_t kHeaderSize = 16;
constexpr uint16_t kEndianFlagLe = 0x0001;
constexpr size_t kMaxBody = 1024 * 1024;      ///< 单帧 body 上限（1 MiB）
constexpr size_t kMaxRows = 4096;             ///< 单表行数上限
constexpr size_t kMaxStr = 4096;              ///< 单字符串上限
constexpr size_t kRowFixed = 24;              ///< 每行定长部分字节数

/** @brief 报文类型（与 Python 侧 MSG_* 一一对应）。 */
constexpr uint16_t MsgHello = 0x0001;
constexpr uint16_t MsgDisplayBeat = 0x0002;
constexpr uint16_t MsgPeerTable = 0x0003;
constexpr uint16_t MsgHealthTable = 0x0004;
constexpr uint16_t MsgBye = 0x0005;
constexpr uint16_t MsgPing = 0x0006;
constexpr uint16_t MsgPong = 0x0007;
constexpr uint16_t MsgHelloAck = 0x0008;
constexpr uint16_t MsgError = 0x8001;

/** @brief HELLO_ACK.code：0=接受，1=拒绝（角色非法/白名单不通过/连接数超限）。 */
constexpr uint32_t AckOk = 0;
constexpr uint32_t AckRejected = 1;

/** @brief ERROR.code：出错原因（对端可据此决定是否重连）。 */
constexpr uint32_t ErrBadFrame = 1;         ///< 帧头/body 不合法
constexpr uint32_t ErrTooManyClients = 2;   ///< 连接数超限
constexpr uint32_t ErrHelloRequired = 3;    ///< 未握手就发了别的报文
constexpr uint32_t ErrBadRole = 4;          ///< 角色不支持/白名单不通过
constexpr uint32_t ErrInternal = 5;         ///< 桥内部错误（编码失败等）

/** @brief 连接角色（HELLO.role）：决定桥的路由与"防回环"过滤。 */
constexpr uint32_t RoleDisplay = 1;      ///< 本端显控：1s beat → simfw/display_beat
constexpr uint32_t RolePeer = 2;         ///< 对端热备：3s 整表 → simfw/peer_health_table
constexpr uint32_t RolePeerMonitor = 3;  ///< 对端监测软件：只收 monitor/plugin_health

/** @brief DISPLAY_BEAT.flags 位定义。 */
constexpr uint32_t BeatFlagOnline = 0x0001;   ///< 1=上线/复位（首次或重启后第一帧）

/** @brief 报文类型转可读名（日志用）。 */
inline const char *msgTypeName(uint16_t t) {
    switch (t) {
    case MsgHello: return "HELLO";
    case MsgDisplayBeat: return "DISPLAY_BEAT";
    case MsgPeerTable: return "PEER_TABLE";
    case MsgHealthTable: return "HEALTH_TABLE";
    case MsgBye: return "BYE";
    case MsgPing: return "PING";
    case MsgPong: return "PONG";
    case MsgHelloAck: return "HELLO_ACK";
    case MsgError: return "ERROR";
    default: return "?";
    }
}

/** @brief 连接角色转可读名（日志用）。 */
inline const char *roleName(uint32_t r) {
    switch (r) {
    case RoleDisplay: return "display";
    case RolePeer: return "peer";
    case RolePeerMonitor: return "peer_monitor";
    default: return "?";
    }
}

// ---------------------------------------------------------------------------
// 基本原语（手工小端序列化：与主机字节序无关）
// ---------------------------------------------------------------------------

inline void putU32(std::string &out, uint32_t v) {
    out.push_back(static_cast<char>((v) & (0xFFU)));
    out.push_back(static_cast<char>(((v) >> (8)) & (0xFFU)));
    out.push_back(static_cast<char>(((v) >> (16)) & (0xFFU)));
    out.push_back(static_cast<char>(((v) >> (24)) & (0xFFU)));
}

inline void putU64(std::string &out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<char>(((v) >> (8 * i)) & (0xFFU)));
    }
}

/** @brief 追加 CDR 风格字符串（u32 len 含 NUL + 字节 + NUL）。超限时写成空串。 */
inline void putStr(std::string &out, const std::string &s) {
    if (s.size() + 1 > kMaxStr) {
        putU32(out, 1);
        out.push_back('\0');
        return;
    }
    putU32(out, static_cast<uint32_t>(s.size() + 1));
    out.append(s);
    out.push_back('\0');
}

/** @brief 只读解析游标：越界即置 fail，后续读取全部失败。 */
class Reader {
public:
    Reader(const char *data, size_t size) : data_(data), size_(size) {}

    /** @brief body 剩余字节数。 */
    size_t remain(void) const { return size_ - pos_; }
    /** @brief 是否全程未越界。 */
    bool ok(void) const { return ok_; }
    /** @brief 是否已读到末尾。 */
    bool atEnd(void) const { return pos_ == size_; }

    uint32_t u32(void) {
        if ((!(ok_)) || (remain() < 4)) { ok_ = false; return 0; }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= ((static_cast<uint32_t>(static_cast<unsigned char>(data_[pos_ + i]))) << (8 * i));
        }
        pos_ += 4;
        return v;
    }

    uint64_t u64(void) {
        if ((!(ok_)) || (remain() < 8)) { ok_ = false; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= ((static_cast<uint64_t>(static_cast<unsigned char>(data_[pos_ + i]))) << (8 * i));
        }
        pos_ += 8;
        return v;
    }

    /** @brief 读 CDR 字符串；长度非法或缺少结尾 NUL 即失败。 */
    std::string str(void) {
        const uint32_t n = u32();
        if ((!(ok_)) || (n == 0) || (n > kMaxStr) || (remain() < n)) { ok_ = false; return std::string(); }
        const char *p = data_ + pos_;
        if (p[n - 1] != '\0') { ok_ = false; return std::string(); }
        pos_ += n;
        return std::string(p, n - 1);
    }

private:
    const char *data_ = nullptr;
    size_t size_ = 0;
    size_t pos_ = 0;
    bool ok_ = true;
};

// ---------------------------------------------------------------------------
// 帧
// ---------------------------------------------------------------------------

/** @brief 组一帧：16 字节头 + body。 */
inline std::string makeFrame(uint16_t msgType, const std::string &body) {
    std::string out;
    out.reserve(kHeaderSize + body.size());
    putU32(out, kMagic);
    putU32(out, (static_cast<uint32_t>(kVersion)) |
                    ((static_cast<uint32_t>(kEndianFlagLe)) << (16)));
    putU32(out, static_cast<uint32_t>(msgType));   // 高 16 位 reserved = 0
    putU32(out, static_cast<uint32_t>(body.size()));
    out.append(body);
    return out;
}

/** @brief 解头部；失败时 err 说明原因。 */
inline bool parseHeader(const char *head, size_t size, uint16_t &msgType,
                        uint32_t &bodyLen, std::string &err) {
    if (size < kHeaderSize) {
        err = "头部不足 16 字节";
        return false;
    }
    Reader r(head, kHeaderSize);
    const uint32_t magic = r.u32();
    const uint32_t verFlags = r.u32();
    const uint32_t typeRsv = r.u32();
    bodyLen = r.u32();
    if (!(r.ok())) {
        err = "头部读取失败";
        return false;
    }
    if (magic != kMagic) {
        err = "magic 不匹配";
        return false;
    }
    if (((verFlags) & (0xFFFFU)) != kVersion) {
        err = "版本不支持";
        return false;
    }
    if ((((verFlags) >> (16)) & (kEndianFlagLe)) == 0) {
        err = "仅支持小端（CDR_LE）";
        return false;
    }
    if (bodyLen > kMaxBody) {
        err = "body 过大";
        return false;
    }
    msgType = static_cast<uint16_t>((typeRsv) & (0xFFFFU));
    return true;
}

/** @brief TCP 流 → 帧序列（处理粘包/半包）。 */
class FrameStream {
public:
    /** @brief 投入一段字节，把解析出的完整帧追加到 out；协议错时返回 false。 */
    bool feed(const char *data, size_t size,
              std::vector<std::pair<uint16_t, std::string> > &out, std::string &err) {
        if ((data != nullptr) && (size > 0)) {
            buf_.append(data, size);
        }
        while (buf_.size() >= kHeaderSize) {
            uint16_t msgType = 0;
            uint32_t bodyLen = 0;
            if (!(parseHeader(buf_.data(), kHeaderSize, msgType, bodyLen, err))) {
                return false;
            }
            const size_t total = kHeaderSize + bodyLen;
            if (buf_.size() < total) {
                break;
            }
            out.push_back(std::make_pair(msgType, buf_.substr(kHeaderSize, bodyLen)));
            buf_.erase(0, total);
        }
        return true;
    }

    /** @brief 尚未成帧的残留字节数（诊断半包）。 */
    size_t pending(void) const { return buf_.size(); }

private:
    std::string buf_;
};

// ---------------------------------------------------------------------------
// 报文编解码
// ---------------------------------------------------------------------------

/** @brief 健康表一行（与 simapi::PluginHealthRow 同构）。 */
struct Row {
    uint32_t kind = 0;      ///< 0 Plugin / 1 Display / 2 PeerHost / 3 PeerPlugin / 4 PeerDisplay
    uint32_t online = 0;    ///< 0/1
    uint32_t state = 0;     ///< simfw::PluginState 序号
    uint32_t reason = 0;    ///< simapi::PluginHealthReason 序号
    uint64_t lastSeenAgeMs = 0;
    std::string objId;

    Row(void) {}
    Row(uint32_t k, std::string id, uint32_t on, uint32_t st, uint32_t rs, uint64_t age)
        : kind(k), online(on), state(st), reason(rs), lastSeenAgeMs(age),
          objId(std::move(id)) {}
};

/** @brief 健康表（PEER_TABLE / HEALTH_TABLE 同一结构）。 */
struct Table {
    uint64_t tableSeq = 0;
    uint64_t tableWallMs = 0;
    std::string fromHostId;
    std::vector<Row> rows;
};

inline std::string encodeDisplayBeat(const std::string &displayId, uint64_t seq,
                                     uint64_t wallMs, uint32_t flags = 0) {
    std::string body;
    putU64(body, seq);
    putU64(body, wallMs);
    putU32(body, flags);
    putStr(body, displayId);
    return makeFrame(MsgDisplayBeat, body);
}

inline bool decodeDisplayBeat(const std::string &body, std::string &displayId,
                              uint64_t &seq, uint64_t &wallMs, uint32_t &flags) {
    Reader r(body.data(), body.size());
    seq = r.u64();
    wallMs = r.u64();
    flags = r.u32();
    displayId = r.str();
    return r.ok();
}

inline std::string encodeHello(uint32_t role, const std::string &name,
                               uint32_t protoVer = kVersion) {
    std::string body;
    putU32(body, role);
    putU32(body, protoVer);
    putStr(body, name);
    return makeFrame(MsgHello, body);
}

inline bool decodeHello(const std::string &body, uint32_t &role, uint32_t &protoVer,
                        std::string &name) {
    Reader r(body.data(), body.size());
    role = r.u32();
    protoVer = r.u32();
    name = r.str();
    return r.ok();
}

inline std::string encodeHelloAck(uint32_t code, uint32_t sessionId, const std::string &info) {
    std::string body;
    putU32(body, code);
    putU32(body, sessionId);
    putStr(body, info);
    return makeFrame(MsgHelloAck, body);
}

inline bool decodeHelloAck(const std::string &body, uint32_t &code, uint32_t &sessionId,
                           std::string &info) {
    Reader r(body.data(), body.size());
    code = r.u32();
    sessionId = r.u32();
    info = r.str();
    return r.ok();
}

inline std::string encodeBye(uint32_t reason, const std::string &note) {
    std::string body;
    putU32(body, reason);
    putStr(body, note);
    return makeFrame(MsgBye, body);
}

inline bool decodeBye(const std::string &body, uint32_t &reason, std::string &note) {
    Reader r(body.data(), body.size());
    reason = r.u32();
    note = r.str();
    return r.ok();
}

inline std::string encodeError(uint32_t code, const std::string &message) {
    std::string body;
    putU32(body, code);
    putStr(body, message);
    return makeFrame(MsgError, body);
}

inline bool decodeError(const std::string &body, uint32_t &code, std::string &message) {
    Reader r(body.data(), body.size());
    code = r.u32();
    message = r.str();
    return r.ok();
}

inline std::string encodePing(void) { return makeFrame(MsgPing, std::string()); }
inline std::string encodePong(void) { return makeFrame(MsgPong, std::string()); }

/** @brief 编码整表（msgType = MsgPeerTable / MsgHealthTable）。 */
inline std::string encodeTable(const Table &t, uint16_t msgType) {
    std::string body;
    putU64(body, t.tableSeq);
    putU64(body, t.tableWallMs);
    putU32(body, static_cast<uint32_t>(t.rows.size()));
    for (size_t i = 0; i < t.rows.size(); ++i) {
        const Row &row = t.rows[i];
        putU32(body, row.kind);
        putU32(body, row.online);
        putU32(body, row.state);
        putU32(body, row.reason);
        putU64(body, row.lastSeenAgeMs);
    }
    for (size_t i = 0; i < t.rows.size(); ++i) {
        putStr(body, t.rows[i].objId);      // 变长区 1：各 objId（顺序与行一致）
    }
    putStr(body, t.fromHostId);             // 变长区 2：fromHostId
    return makeFrame(msgType, body);
}

/** @brief 解码整表；长度/上限/越界任一不符即返回 false。 */
inline bool decodeTable(const std::string &body, Table &out) {
    Reader r(body.data(), body.size());
    out.tableSeq = r.u64();
    out.tableWallMs = r.u64();
    const uint32_t n = r.u32();
    if ((!(r.ok())) || (n > kMaxRows)) {
        return false;
    }
    if (body.size() < 20 + kRowFixed * n) {
        return false;
    }
    out.rows.clear();
    out.rows.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        Row row;
        row.kind = r.u32();
        row.online = r.u32();
        row.state = r.u32();
        row.reason = r.u32();
        row.lastSeenAgeMs = r.u64();
        out.rows.push_back(row);
    }
    for (uint32_t i = 0; i < n; ++i) {
        out.rows[i].objId = r.str();
    }
    out.fromHostId = r.str();
    return (r.ok()) && (r.atEnd());
}

}  // namespace wire
}  // namespace simapi
