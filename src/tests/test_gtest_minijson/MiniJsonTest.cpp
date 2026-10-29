/**
 * @file MiniJsonTest.cpp
 * @brief 用 GTest 锁住 simfw::json 的现有行为（注释、类型、失败信息）。
 *
 * 断言放在 TEST 本体里。写到子函数里的 ASSERT_* 只会退出子函数，不会退出用例。
 */

#include "simfw/MiniJson.h"

#include <gtest/gtest.h>

#include <string>

TEST(MiniJson, ReadsObjectWithComment) {
    const std::string text =
        "{\n"
        "  // 监听端口\n"
        "  \"listenPort\": 6000,\n"
        "  \"name\": \"显控\",\n"
        "  \"enabled\": true,\n"
        "  \"note\": null,\n"
        "  \"roles\": [\"display\", 1, \"peer\"]\n"
        "}";

    simfw::json::Value root;
    std::string err;
    ASSERT_TRUE(simfw::json::parse(text, &root, &err)) << err;
    ASSERT_TRUE(root.isObj());

    const simfw::json::Value *port = root.find("listenPort");
    ASSERT_NE(nullptr, port);
    EXPECT_EQ(6000, port->asInt(0));

    const simfw::json::Value *name = root.find("name");
    ASSERT_NE(nullptr, name);
    EXPECT_EQ(std::string("显控"), name->asString());
    EXPECT_EQ(static_cast<long long>(0), name->asInt(0));

    const simfw::json::Value *enabled = root.find("enabled");
    ASSERT_NE(nullptr, enabled);
    EXPECT_TRUE(enabled->asBool(false));

    const simfw::json::Value *note = root.find("note");
    ASSERT_NE(nullptr, note);
    EXPECT_TRUE(note->isNull());

    EXPECT_EQ(nullptr, root.find("missing"));

    const simfw::json::Value *roles = root.find("roles");
    ASSERT_NE(nullptr, roles);
    const std::vector<std::string> list = roles->asStringList();
    ASSERT_EQ(static_cast<std::size_t>(2), list.size());
    EXPECT_EQ(std::string("display"), list[0]);
    EXPECT_EQ(std::string("peer"), list[1]);
}

TEST(MiniJson, EmptyObject) {
    simfw::json::Value root;
    std::string err;
    ASSERT_TRUE(simfw::json::parse("{}", &root, &err)) << err;
    EXPECT_TRUE(root.isObj());
    EXPECT_EQ(nullptr, root.find("a"));
}

TEST(MiniJson, RejectsTrailingComma) {
    simfw::json::Value root;
    std::string err;
    EXPECT_FALSE(simfw::json::parse("{ \"a\": 1, }", &root, &err));
    EXPECT_FALSE(err.empty());
}

TEST(MiniJson, RejectsTrailingJunk) {
    simfw::json::Value root;
    std::string err;
    EXPECT_FALSE(simfw::json::parse("1 2", &root, &err));
    EXPECT_NE(std::string::npos, err.find("多余"));
}

TEST(MiniJson, MissingFile) {
    simfw::json::Value root;
    std::string err;
    EXPECT_FALSE(simfw::json::loadFile(
        "this-file-should-not-exist-gtest.json", &root, &err));
    EXPECT_NE(std::string::npos, err.find("打不开"));
}
