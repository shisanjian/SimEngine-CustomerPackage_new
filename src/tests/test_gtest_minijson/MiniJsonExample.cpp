/**
 * @file MiniJsonExample.cpp
 * @brief 演示插件怎样用 MiniJson 读自己的配置。
 *
 * 本文件编进 test_gtest_minijson。用例 MiniJson.UsageExample 会调用下面的函数。
 * MiniJson 能读对象、数组、字符串、数字、true、false、null，以及行注释 //。
 * 它不支持块注释。数字先按小数保存，需要整数时再调用 asInt。
 */

#include "simfw/MiniJson.h"  // parse、loadFile，以及 JSON 值的查找和取值

#include <gtest/gtest.h>  // TEST、EXPECT_*、ASSERT_*

#include <cstdio>   // std::remove，用完后删掉临时文件
#include <fstream>  // 把示例 JSON 写到磁盘
#include <string>   // 配置里的名字和错误文字
#include <vector>   // 配置里的角色列表

namespace {

/**
 * @brief 从 JSON 里取出的监听配置。字段没写时使用构造函数里的默认值。
 */
struct ListenSettings {
    int port;                          // 监听端口，缺省 6000
    std::string name;                  // 显示名字，缺省空串
    bool enabled;                      // 是否启用，缺省 false
    std::vector<std::string> roles;    // 角色名字列表，缺省空
    std::string error;                 // 解析失败时的原因；成功时为空

    /** @brief 先填上“没读到配置”时的默认值。 */
    ListenSettings(void) : port(6000), enabled(false) {}
};

/**
 * @brief 从已经解析好的根对象里取出监听配置。
 * @param root parse 或 loadFile 得到的根。调用前应已经确认解析成功。
 * @param out 结果写到这里。找不到的字段保持 out 里原来的值。
 *
 * find 找不到键时返回空指针，这里就不改对应字段。
 * asInt、asString、asBool 在类型对不上时返回括号里的默认值，不会改 error。
 */
void fillListenSettings(const simfw::json::Value &root, ListenSettings *out) {
    const simfw::json::Value *port = root.find("listenPort");  // 按键名找端口
    if (port) {                                                 // 键存在才覆盖默认端口
        out->port = static_cast<int>(port->asInt(6000));        // 数字转成整数，类型不对就用 6000
    }
    const simfw::json::Value *name = root.find("name");         // 按键名找显示名字
    if (name) {
        out->name = name->asString();                           // 取出字符串；不是字符串则为空
    }
    const simfw::json::Value *enabled = root.find("enabled");   // 按键名找开关
    if (enabled) {
        out->enabled = enabled->asBool(false);                  // 取出布尔值；类型不对则为 false
    }
    const simfw::json::Value *roles = root.find("roles");       // 按键名找角色数组
    if (roles) {
        out->roles = roles->asStringList();                     // 只保留数组里的字符串，数字会被跳过
    }
}

/**
 * @brief 从一段 JSON 文字读出监听配置。
 * @param text 整段 JSON，可以带 // 行注释。
 * @return 成功时 error 为空，字段来自文字；失败时 error 有原因，端口仍是默认 6000。
 */
ListenSettings readListenSettings(const std::string &text) {
    ListenSettings settings;                                         // 先放默认值
    simfw::json::Value root;                                         // 解析后的根对象
    if (!(simfw::json::parse(text, &root, &settings.error))) {         // 语法错误时 error 里有原因
        return settings;                                             // 不再取字段，调用者看 error
    }
    fillListenSettings(root, &settings);                             // 语法正确，再按键名取值
    return settings;
}

/**
 * @brief 从文件读出监听配置。
 * @param path 配置文件路径。
 * @param out 成功时写入解析结果。失败时 error 里有原因，其余字段回到默认值。
 * @return 文件打得开并且语法正确时返回 true。
 */
bool loadListenSettings(const std::string &path, ListenSettings *out) {
    if (!(out)) {                                              // 没有地方可写，直接失败
        return false;
    }
    *out = ListenSettings();                                 // 先清成默认值，避免留下上一次的内容
    simfw::json::Value root;
    if (!(simfw::json::loadFile(path, &root, &out->error))) {  // 打不开或语法错都会失败
        return false;
    }
    fillListenSettings(root, out);                           // 文件内容正确，取出字段
    return true;
}

}  // namespace

/**
 * @brief 走一遍“文字解析、错误文字、写文件再读回”这三步。
 *
 * 这是插件读自己配置时可以照着抄的写法。
 */
TEST(MiniJson, UsageExample) {
    const std::string text =                 // 一段带行注释的配置
        "{\n"
        "  // 插件自己的配置\n"               // // 注释应被跳过，不参与取值
        "  \"listenPort\": 6100,\n"
        "  \"name\": \"显控\",\n"
        "  \"enabled\": true,\n"
        "  \"roles\": [\"display\", \"peer\"]\n"
        "}";

    const ListenSettings fromText = readListenSettings(text);          // 不经过文件，直接解析这段文字
    EXPECT_TRUE(fromText.error.empty()) << fromText.error;             // 成功时不应有错误原因
    EXPECT_EQ(6100, fromText.port);                                     // 端口按 JSON 里的 6100
    EXPECT_EQ(std::string("显控"), fromText.name);                      // 中文名字应原样读出
    EXPECT_TRUE(fromText.enabled);                                      // enabled 为 true
    ASSERT_EQ(static_cast<std::size_t>(2), fromText.roles.size());      // 先确认有两个角色，再按下标读
    EXPECT_EQ(std::string("display"), fromText.roles[0]);               // 数组第一个是 display
    EXPECT_EQ(std::string("peer"), fromText.roles[1]);                  // 数组第二个是 peer

    const ListenSettings broken = readListenSettings("{ \"listenPort\": 1, }");  // 行尾多了一个逗号
    EXPECT_FALSE(broken.error.empty());                                          // 这种写法应解析失败
    EXPECT_EQ(6000, broken.port);                                                // 失败后保持默认端口，不用半截结果

    const char *path = "minijson_usage_example.json";  // 写在当前工作目录，跑完就删
    {
        std::ofstream out(path, std::ios::binary);     // 按字节写出，避免换行被系统改写
        ASSERT_TRUE(out.good());                       // 文件打不开就不要继续写
        out << text;                                   // 把上面那段 JSON 写入磁盘
    }
    ListenSettings fromFile;
    EXPECT_TRUE(loadListenSettings(path, &fromFile));           // 从刚写的文件再读回来
    EXPECT_EQ(6100, fromFile.port);                             // 文件里的端口应和文字一致
    EXPECT_EQ(std::string("显控"), fromFile.name);              // 文件里的中文名字也应一致
    (void)std::remove(path);                                          // 删掉临时文件，不留在工作目录

    ListenSettings missing;
    EXPECT_FALSE(loadListenSettings("minijson_usage_example_missing.json", &missing));  // 这个文件不存在
    EXPECT_NE(std::string::npos, missing.error.find("打不开"));                         // 错误原因应说明打不开
}
