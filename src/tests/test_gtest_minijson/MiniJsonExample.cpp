/**
 * @file MiniJsonExample.cpp
 * @brief MiniJson 的使用示例。插件读自己的 JSON 时按这里写。
 *
 * 本文件由 test_gtest_minijson 编译。用例 MiniJson.UsageExample 会调用下面两个函数。
 */

#include "simfw/MiniJson.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

struct ListenSettings {
    int port;
    std::string name;
    bool enabled;
    std::vector<std::string> roles;
    std::string error;

    ListenSettings() : port(6000), enabled(false) {}
};

void fillListenSettings(const simfw::json::Value &root, ListenSettings *out) {
    const simfw::json::Value *port = root.find("listenPort");
    if (port) {
        out->port = static_cast<int>(port->asInt(6000));
    }
    const simfw::json::Value *name = root.find("name");
    if (name) {
        out->name = name->asString();
    }
    const simfw::json::Value *enabled = root.find("enabled");
    if (enabled) {
        out->enabled = enabled->asBool(false);
    }
    const simfw::json::Value *roles = root.find("roles");
    if (roles) {
        out->roles = roles->asStringList();
    }
}

ListenSettings readListenSettings(const std::string &text) {
    ListenSettings settings;
    simfw::json::Value root;
    if (!simfw::json::parse(text, &root, &settings.error)) {
        return settings;
    }
    fillListenSettings(root, &settings);
    return settings;
}

bool loadListenSettings(const std::string &path, ListenSettings *out) {
    if (!out) {
        return false;
    }
    *out = ListenSettings();
    simfw::json::Value root;
    if (!simfw::json::loadFile(path, &root, &out->error)) {
        return false;
    }
    fillListenSettings(root, out);
    return true;
}

}  // namespace

TEST(MiniJson, UsageExample) {
    const std::string text =
        "{\n"
        "  // 插件自己的配置\n"
        "  \"listenPort\": 6100,\n"
        "  \"name\": \"显控\",\n"
        "  \"enabled\": true,\n"
        "  \"roles\": [\"display\", \"peer\"]\n"
        "}";

    const ListenSettings fromText = readListenSettings(text);
    EXPECT_TRUE(fromText.error.empty()) << fromText.error;
    EXPECT_EQ(6100, fromText.port);
    EXPECT_EQ(std::string("显控"), fromText.name);
    EXPECT_TRUE(fromText.enabled);
    ASSERT_EQ(static_cast<std::size_t>(2), fromText.roles.size());
    EXPECT_EQ(std::string("display"), fromText.roles[0]);
    EXPECT_EQ(std::string("peer"), fromText.roles[1]);

    const ListenSettings broken = readListenSettings("{ \"listenPort\": 1, }");
    EXPECT_FALSE(broken.error.empty());
    EXPECT_EQ(6000, broken.port);

    const char *path = "minijson_usage_example.json";
    {
        std::ofstream out(path, std::ios::binary);
        ASSERT_TRUE(out.good());
        out << text;
    }
    ListenSettings fromFile;
    EXPECT_TRUE(loadListenSettings(path, &fromFile));
    EXPECT_EQ(6100, fromFile.port);
    EXPECT_EQ(std::string("显控"), fromFile.name);
    std::remove(path);

    ListenSettings missing;
    EXPECT_FALSE(loadListenSettings("minijson_usage_example_missing.json", &missing));
    EXPECT_NE(std::string::npos, missing.error.find("打不开"));
}
