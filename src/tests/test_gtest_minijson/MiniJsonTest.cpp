/**
 * @file MiniJsonTest.cpp
 * @brief 把 simfw::json 现在的行为固定下来：注释、类型和失败原因。
 *
 * 断言写在 TEST 里面。如果把 ASSERT_* 写进被调用的子函数，失败只会从子函数返回，
 * 不会结束整条用例，后面的检查仍会跑。所以需要“失败就停”的检查留在 TEST 本体。
 */

#include "simfw/MiniJson.h"  // 被测的 parse 和 loadFile

#include <gtest/gtest.h>  // TEST、ASSERT_*、EXPECT_*

#include <string>  // 保存 JSON 文字和错误原因

/**
 * @brief 读一个带行注释的对象，并按类型取出字段。
 *
 * // 注释应被跳过。null 是空值，不是数字也不是字符串。
 * 数组里夹着数字时，asStringList 只留下字符串。
 * 用字符串去调用 asInt，应得到调用者给的默认值，而不是把文字硬转成数字。
 */
TEST(MiniJson, ReadsObjectWithComment) {
    const std::string text =          // 覆盖对象、注释、数字、字符串、布尔、null 和数组
        "{\n"
        "  // 监听端口\n"              // 这一行应被忽略
        "  \"listenPort\": 6000,\n"
        "  \"name\": \"显控\",\n"
        "  \"enabled\": true,\n"
        "  \"note\": null,\n"
        "  \"roles\": [\"display\", 1, \"peer\"]\n"  // 中间的 1 不是字符串
        "}";

    simfw::json::Value root;                                   // 解析结果放这里
    std::string err;                                           // 失败原因放这里
    ASSERT_TRUE(simfw::json::parse(text, &root, &err)) << err; // 这段文字必须能解析；失败就停
    ASSERT_TRUE(root.isObj());                                 // 根必须是对象，后面才能 find

    const simfw::json::Value *port = root.find("listenPort");  // 找端口字段
    ASSERT_NE(nullptr, port);                                  // 找不到就不要继续取值
    EXPECT_EQ(6000, port->asInt(0));                           // 数字 6000 应按整数读出

    const simfw::json::Value *name = root.find("name");        // 找名字字段
    ASSERT_NE(nullptr, name);
    EXPECT_EQ(std::string("显控"), name->asString());          // 中文按字符串读出
    EXPECT_EQ(static_cast<long long>(0), name->asInt(0));      // 字符串不是整数，返回默认值 0

    const simfw::json::Value *enabled = root.find("enabled");  // 找开关字段
    ASSERT_NE(nullptr, enabled);
    EXPECT_TRUE(enabled->asBool(false));                       // true 应读成布尔真

    const simfw::json::Value *note = root.find("note");        // 找空值字段
    ASSERT_NE(nullptr, note);
    EXPECT_TRUE(note->isNull());                               // JSON 的 null 要能认出来

    EXPECT_EQ(nullptr, root.find("missing"));                  // 没有的键应返回空指针，而不是造一个空值

    const simfw::json::Value *roles = root.find("roles");      // 找角色数组
    ASSERT_NE(nullptr, roles);
    const std::vector<std::string> list = roles->asStringList();       // 只收集字符串元素
    ASSERT_EQ(static_cast<std::size_t>(2), list.size());                // 数字 1 被跳过，所以只剩 2 个
    EXPECT_EQ(std::string("display"), list[0]);                         // 第一个字符串
    EXPECT_EQ(std::string("peer"), list[1]);                            // 第三个元素变成列表里的第二个
}

/**
 * @brief 空对象能解析，但里面没有任何键。
 */
TEST(MiniJson, EmptyObject) {
    simfw::json::Value root;
    std::string err;
    ASSERT_TRUE(simfw::json::parse("{}", &root, &err)) << err;  // 一对花括号是合法对象
    EXPECT_TRUE(root.isObj());                                  // 类型仍是对象
    EXPECT_EQ(nullptr, root.find("a"));                         // 对象里没有 a
}

/**
 * @brief 对象最后一个元素后面不能再加逗号。
 */
TEST(MiniJson, RejectsTrailingComma) {
    simfw::json::Value root;
    std::string err;
    EXPECT_FALSE(simfw::json::parse("{ \"a\": 1, }", &root, &err));  // 1 后面的逗号是非法的
    EXPECT_FALSE(err.empty());                                       // 失败时必须给出原因，不能是空串
}

/**
 * @brief 解析完一个值之后，后面不能再剩别的内容。
 */
TEST(MiniJson, RejectsTrailingJunk) {
    simfw::json::Value root;
    std::string err;
    EXPECT_FALSE(simfw::json::parse("1 2", &root, &err));              // 读完数字 1，后面的 2 是多余的
    EXPECT_NE(std::string::npos, err.find("多余"));                    // 原因里应出现“多余”
}

/**
 * @brief 文件不存在时，loadFile 失败，原因里说明打不开。
 */
TEST(MiniJson, MissingFile) {
    simfw::json::Value root;
    std::string err;
    EXPECT_FALSE(simfw::json::loadFile(                                // 这个名字故意不存在
        "this-file-should-not-exist-gtest.json", &root, &err));
    EXPECT_NE(std::string::npos, err.find("打不开"));                  // 原因里应出现“打不开”
}
