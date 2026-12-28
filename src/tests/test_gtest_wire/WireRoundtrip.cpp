/**
 * @file WireRoundtrip.cpp
 * @brief 检查网络帧能编码再解码，半包能拼上，粘包能拆开。
 *
 * 帧头按字节从小到大存放，不依赖这台机器是大端还是小端。
 * 所以 x86_64 和麒麟上的飞腾、鲲鹏得到的字节相同。
 */

#include "simapi/link_wire.h"  // 帧的编码、解码和帧头常量

#include <gtest/gtest.h>  // TEST、ASSERT_*、EXPECT_*

#include <string>   // 帧和名字都是字符串
#include <utility>  // pair：前面是消息类型，后面是消息体
#include <vector>   // 一次喂入可能拆出多帧

namespace {

using simapi::wire::FrameStream;      // 把字节流拼成完整帧
using simapi::wire::MsgHealthTable;   // 健康表的消息类型编号
using simapi::wire::MsgHello;         // 握手消息的类型编号
using simapi::wire::MsgPing;          // 心跳请求的类型编号
using simapi::wire::MsgPong;          // 心跳应答的类型编号
using simapi::wire::RoleDisplay;      // 显控这个角色的编号
using simapi::wire::Row;              // 健康表里的一行
using simapi::wire::Table;            // 一整张健康表
using simapi::wire::decodeHello;      // 从消息体还原握手内容
using simapi::wire::decodeTable;      // 从消息体还原健康表
using simapi::wire::encodeHello;      // 把握手编成一帧
using simapi::wire::encodePing;       // 把心跳请求编成一帧
using simapi::wire::encodePong;       // 把心跳应答编成一帧
using simapi::wire::encodeTable;      // 把健康表编成一帧
using simapi::wire::kHeaderSize;      // 帧头固定长度
using simapi::wire::kMagic;           // 帧头前四个字节组成的魔数
using simapi::wire::msgTypeName;      // 把类型编号变成可读名字
using simapi::wire::parseHeader;      // 只解析帧头，不解析消息体
using simapi::wire::roleName;         // 把角色编号变成可读名字

/**
 * @brief 从一整帧里取出消息类型和消息体。
 * @param frame 编码函数返回的完整帧，帧头加消息体。
 * @param msgType 成功时写入消息类型编号。
 * @param body 成功时写入消息体，不含帧头。
 * @param err 失败时写入原因。
 * @return 帧头合法，并且帧的总长度正好等于帧头加消息体长度时返回 true。
 */
bool takeBody(const std::string &frame, uint16_t &msgType, std::string &body,
              std::string &err) {
    uint32_t bodyLen = 0;                                                 // 帧头里声明的消息体长度
    if (!(parseHeader(frame.data(), frame.size(), msgType, bodyLen, err))) {  // 魔数或长度不对
        return false;
    }
    if (frame.size() != kHeaderSize + bodyLen) {                          // 实际字节数和声明不一致
        err = "帧长度与 bodyLen 不一致";
        return false;
    }
    body.assign(frame, kHeaderSize, bodyLen);                             // 跳过帧头，拷贝消息体
    return true;
}

}  // namespace

/**
 * @brief 帧头前四个字节必须是 S、I、M、B，按这个顺序放。
 *
 * 这四个字母拼成的整数是 0x424D4953。名字 SIMB 从左往右读，
 * 整数按小端存放时，最低字节是 S。两边写法不同，表示的是同一组字节。
 */
TEST(Wire, MagicIsLittleEndianBytes) {
    const std::string frame = encodePing();                               // 用最短的心跳帧看帧头
    ASSERT_GE(frame.size(), kHeaderSize);                                 // 至少要有完整帧头
    EXPECT_EQ('S', frame[0]);                                              // 第 1 个字节
    EXPECT_EQ('I', frame[1]);                                              // 第 2 个字节
    EXPECT_EQ('M', frame[2]);                                              // 第 3 个字节
    EXPECT_EQ('B', frame[3]);                                              // 第 4 个字节
    EXPECT_EQ(kMagic, static_cast<uint32_t>(0x424D4953U));                 // 常量应等于这四个字节的小端整数
    EXPECT_STREQ("PING", msgTypeName(MsgPing));                           // 类型编号能转成名字
    EXPECT_STREQ("display", roleName(RoleDisplay));                       // 角色编号能转成名字
}

/**
 * @brief 握手帧编码后再解码，角色、版本和名字应原样回来。
 */
TEST(Wire, HelloRoundtrip) {
    const std::string frame = encodeHello(RoleDisplay, "显控A", 1);       // 角色、中文名字、版本 1
    uint16_t msgType = 0;
    std::string body;
    std::string err;
    ASSERT_TRUE(takeBody(frame, msgType, body, err)) << err;              // 先拆出消息体
    EXPECT_EQ(MsgHello, msgType);                                         // 类型应是握手

    uint32_t role = 0;
    uint32_t ver = 0;
    std::string name;
    ASSERT_TRUE(decodeHello(body, role, ver, name));                      // 再还原握手字段
    EXPECT_EQ(RoleDisplay, role);                                         // 角色仍是显控
    EXPECT_EQ(1U, ver);                                                   // 版本仍是 1
    EXPECT_EQ(std::string("显控A"), name);                                // 中文名字没有被截断
}

/**
 * @brief 消息体被截短后，解码应失败，不能当成一条完整握手。
 */
TEST(Wire, TruncatedHelloBodyFails) {
    const std::string frame = encodeHello(RoleDisplay, "显控A", 1);
    uint16_t msgType = 0;
    std::string body;
    std::string err;
    ASSERT_TRUE(takeBody(frame, msgType, body, err)) << err;              // 先拿到完整消息体
    ASSERT_GT(body.size(), static_cast<std::size_t>(2));                  // 确认原来比 2 字节长，截短才有意义
    body.resize(2);                                                       // 只留前两个字节，名字和其余字段都没了

    uint32_t role = 0;
    uint32_t ver = 0;
    std::string name;
    EXPECT_FALSE(decodeHello(body, role, ver, name));                     // 残缺消息体不能解码成功
}

/**
 * @brief 魔数被改掉，或者字节数不够一个帧头，解析都应失败。
 */
TEST(Wire, BadMagicAndShortHeader) {
    std::string frame = encodePing();
    frame[0] = 'X';                                                       // 把 S 改成 X，魔数不再是 SIMB
    uint16_t msgType = 0;
    uint32_t bodyLen = 0;
    std::string err;
    EXPECT_FALSE(parseHeader(frame.data(), frame.size(), msgType, bodyLen, err));
    EXPECT_NE(std::string::npos, err.find("magic"));                      // 原因里应提到 magic

    err.clear();                                                          // 清掉上一次的原因，避免误判
    EXPECT_FALSE(parseHeader("abc", 3, msgType, bodyLen, err));           // 3 个字节不够帧头
    EXPECT_NE(std::string::npos, err.find("16"));                         // 原因里应提到帧头需要的长度
}

/**
 * @brief 先只喂半帧，再喂完；然后一次喂进两帧，应拆成两条。
 *
 * 网络读数据时常常一次拿不齐一帧，也可能一次拿到两帧。FrameStream 负责把它们分开。
 */
TEST(Wire, HalfPacketThenStickyPair) {
    const std::string hello = encodeHello(RoleDisplay, "显控A", 1);       // 一条完整握手帧
    FrameStream stream;                                                   // 用来拼半包、拆粘包
    std::vector<std::pair<uint16_t, std::string> > frames;                // 已经拆出的完整帧
    std::string err;

    ASSERT_TRUE(stream.feed(hello.data(), 5, frames, err)) << err;        // 先喂 5 个字节，不够一帧
    EXPECT_TRUE(frames.empty());                                          // 半包阶段不应交出完整帧
    EXPECT_EQ(static_cast<std::size_t>(5), stream.pending());             // 这 5 个字节还留在流里

    ASSERT_TRUE(stream.feed(hello.data() + 5, hello.size() - 5, frames, err)) << err;  // 把剩下的喂完
    ASSERT_EQ(static_cast<std::size_t>(1), frames.size());                // 现在应正好得到 1 帧
    EXPECT_EQ(MsgHello, frames[0].first);                                 // 类型是握手
    EXPECT_EQ(static_cast<std::size_t>(0), stream.pending());             // 流里不应再残留字节

    const std::string blob = encodePing() + encodePong();                 // 两帧首尾相接，模拟粘包
    frames.clear();                                                       // 清掉上一帧，只看这次喂入的结果
    ASSERT_TRUE(stream.feed(blob.data(), blob.size(), frames, err)) << err;
    ASSERT_EQ(static_cast<std::size_t>(2), frames.size());                // 一次喂入应拆出 2 帧
    EXPECT_EQ(MsgPing, frames[0].first);                                  // 先是心跳请求
    EXPECT_TRUE(frames[0].second.empty());                                // 心跳请求没有消息体
    EXPECT_EQ(MsgPong, frames[1].first);                                  // 然后是心跳应答
    EXPECT_EQ(static_cast<std::size_t>(0), stream.pending());             // 两帧都交完，流里为空
}

/**
 * @brief 健康表编码后再解码，序号、时间、主机和一行状态应一致。
 */
TEST(Wire, HealthTableRoundtrip) {
    Table in;                                                             // 要发出去的表
    in.tableSeq = 3;                                                      // 表的序号
    in.tableWallMs = 1000;                                                // 墙上的毫秒时间
    in.fromHostId = "host-a";                                             // 来自哪台主机
    in.rows.push_back(Row(0, "simengine.core", 1, 2, 0, 15));             // 一行：插件在线，距上次看见 15 毫秒

    const std::string frame = encodeTable(in, MsgHealthTable);           // 编成健康表帧
    uint16_t msgType = 0;
    std::string body;
    std::string err;
    ASSERT_TRUE(takeBody(frame, msgType, body, err)) << err;
    EXPECT_EQ(MsgHealthTable, msgType);                                  // 类型应是健康表

    Table out;                                                            // 解出来的表
    ASSERT_TRUE(decodeTable(body, out));
    EXPECT_EQ(static_cast<uint64_t>(3), out.tableSeq);
    EXPECT_EQ(static_cast<uint64_t>(1000), out.tableWallMs);
    EXPECT_EQ(std::string("host-a"), out.fromHostId);
    ASSERT_EQ(static_cast<std::size_t>(1), out.rows.size());             // 先确认有一行，再读字段
    EXPECT_EQ(std::string("simengine.core"), out.rows[0].objId);         // 这一行的对象标识
    EXPECT_EQ(1U, out.rows[0].online);                                   // 在线标志
    EXPECT_EQ(static_cast<uint64_t>(15), out.rows[0].lastSeenAgeMs);     // 距上次看见的毫秒数
}
