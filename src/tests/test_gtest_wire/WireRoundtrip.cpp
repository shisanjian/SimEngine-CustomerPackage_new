/**
 * @file WireRoundtrip.cpp
 * @brief 线协议往返、半包、粘包。不依赖主机字节序。
 */

#include "simapi/link_wire.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using simapi::wire::FrameStream;
using simapi::wire::MsgHealthTable;
using simapi::wire::MsgHello;
using simapi::wire::MsgPing;
using simapi::wire::MsgPong;
using simapi::wire::RoleDisplay;
using simapi::wire::Row;
using simapi::wire::Table;
using simapi::wire::decodeHello;
using simapi::wire::decodeTable;
using simapi::wire::encodeHello;
using simapi::wire::encodePing;
using simapi::wire::encodePong;
using simapi::wire::encodeTable;
using simapi::wire::kHeaderSize;
using simapi::wire::kMagic;
using simapi::wire::msgTypeName;
using simapi::wire::parseHeader;
using simapi::wire::roleName;

bool takeBody(const std::string &frame, uint16_t &msgType, std::string &body,
              std::string &err) {
    uint32_t bodyLen = 0;
    if (!parseHeader(frame.data(), frame.size(), msgType, bodyLen, err)) {
        return false;
    }
    if (frame.size() != kHeaderSize + bodyLen) {
        err = "帧长度与 bodyLen 不一致";
        return false;
    }
    body.assign(frame, kHeaderSize, bodyLen);
    return true;
}

}  // namespace

TEST(Wire, MagicIsLittleEndianBytes) {
    const std::string frame = encodePing();
    ASSERT_GE(frame.size(), kHeaderSize);
    EXPECT_EQ('S', frame[0]);
    EXPECT_EQ('I', frame[1]);
    EXPECT_EQ('M', frame[2]);
    EXPECT_EQ('B', frame[3]);
    EXPECT_EQ(kMagic, static_cast<uint32_t>(0x424D4953u));
    EXPECT_STREQ("PING", msgTypeName(MsgPing));
    EXPECT_STREQ("display", roleName(RoleDisplay));
}

TEST(Wire, HelloRoundtrip) {
    const std::string frame = encodeHello(RoleDisplay, "显控A", 1);
    uint16_t msgType = 0;
    std::string body;
    std::string err;
    ASSERT_TRUE(takeBody(frame, msgType, body, err)) << err;
    EXPECT_EQ(MsgHello, msgType);

    uint32_t role = 0;
    uint32_t ver = 0;
    std::string name;
    ASSERT_TRUE(decodeHello(body, role, ver, name));
    EXPECT_EQ(RoleDisplay, role);
    EXPECT_EQ(1u, ver);
    EXPECT_EQ(std::string("显控A"), name);
}

TEST(Wire, TruncatedHelloBodyFails) {
    const std::string frame = encodeHello(RoleDisplay, "显控A", 1);
    uint16_t msgType = 0;
    std::string body;
    std::string err;
    ASSERT_TRUE(takeBody(frame, msgType, body, err)) << err;
    ASSERT_GT(body.size(), static_cast<std::size_t>(2));
    body.resize(2);

    uint32_t role = 0;
    uint32_t ver = 0;
    std::string name;
    EXPECT_FALSE(decodeHello(body, role, ver, name));
}

TEST(Wire, BadMagicAndShortHeader) {
    std::string frame = encodePing();
    frame[0] = 'X';
    uint16_t msgType = 0;
    uint32_t bodyLen = 0;
    std::string err;
    EXPECT_FALSE(parseHeader(frame.data(), frame.size(), msgType, bodyLen, err));
    EXPECT_NE(std::string::npos, err.find("magic"));

    err.clear();
    EXPECT_FALSE(parseHeader("abc", 3, msgType, bodyLen, err));
    EXPECT_NE(std::string::npos, err.find("16"));
}

TEST(Wire, HalfPacketThenStickyPair) {
    const std::string hello = encodeHello(RoleDisplay, "显控A", 1);
    FrameStream stream;
    std::vector<std::pair<uint16_t, std::string> > frames;
    std::string err;

    ASSERT_TRUE(stream.feed(hello.data(), 5, frames, err)) << err;
    EXPECT_TRUE(frames.empty());
    EXPECT_EQ(static_cast<std::size_t>(5), stream.pending());

    ASSERT_TRUE(stream.feed(hello.data() + 5, hello.size() - 5, frames, err)) << err;
    ASSERT_EQ(static_cast<std::size_t>(1), frames.size());
    EXPECT_EQ(MsgHello, frames[0].first);
    EXPECT_EQ(static_cast<std::size_t>(0), stream.pending());

    const std::string blob = encodePing() + encodePong();
    frames.clear();
    ASSERT_TRUE(stream.feed(blob.data(), blob.size(), frames, err)) << err;
    ASSERT_EQ(static_cast<std::size_t>(2), frames.size());
    EXPECT_EQ(MsgPing, frames[0].first);
    EXPECT_TRUE(frames[0].second.empty());
    EXPECT_EQ(MsgPong, frames[1].first);
    EXPECT_EQ(static_cast<std::size_t>(0), stream.pending());
}

TEST(Wire, HealthTableRoundtrip) {
    Table in;
    in.tableSeq = 3;
    in.tableWallMs = 1000;
    in.fromHostId = "host-a";
    in.rows.push_back(Row(0, "simengine.core", 1, 2, 0, 15));

    const std::string frame = encodeTable(in, MsgHealthTable);
    uint16_t msgType = 0;
    std::string body;
    std::string err;
    ASSERT_TRUE(takeBody(frame, msgType, body, err)) << err;
    EXPECT_EQ(MsgHealthTable, msgType);

    Table out;
    ASSERT_TRUE(decodeTable(body, out));
    EXPECT_EQ(static_cast<uint64_t>(3), out.tableSeq);
    EXPECT_EQ(static_cast<uint64_t>(1000), out.tableWallMs);
    EXPECT_EQ(std::string("host-a"), out.fromHostId);
    ASSERT_EQ(static_cast<std::size_t>(1), out.rows.size());
    EXPECT_EQ(std::string("simengine.core"), out.rows[0].objId);
    EXPECT_EQ(1u, out.rows[0].online);
    EXPECT_EQ(static_cast<uint64_t>(15), out.rows[0].lastSeenAgeMs);
}
