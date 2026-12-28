/**
 * @file XmlExample.cpp
 * @brief 演示插件怎样用 simfw::xml 读写自己的一小段配置。
 *
 * 本文件编进 test_gtest_xml。用例 Xml.UsageExample 会先写成文字，再读回来。
 * 和 MiniJson 一样，断言留在 TEST 里面。
 */

#include "simfw/Xml.h"  // parse、Document、节点的属性和子节点

#include <gtest/gtest.h>  // TEST、ASSERT_TRUE、EXPECT_EQ

#include <cstdio>   // C 标准库。本示例当前没有调用，头文件和 XmlTest.cpp 保持一致
#include <string>   // 配置文字和错误原因

namespace {

/**
 * @brief 从 XML 里取出的桥接配置。
 */
struct BridgeSettings {
    int port;             // listen 节点的 port 属性，缺省 6000
    bool enabled;         // listen 节点的 enabled 属性，缺省 false
    std::string peer;     // peer 节点的 name 属性
    std::string note;     // note 节点的正文
    std::string error;    // 解析或结构不对时的原因

    /** @brief 没读到配置时的默认值。 */
    BridgeSettings(void) : port(6000), enabled(false) {}
};

/**
 * @brief 从一段 XML 文字读出桥接配置。
 * @param text 完整的 XML 文字。
 * @param out 成功时写入结果。失败时 error 有原因，其余字段先被清回默认值。
 * @return 语法正确，并且根下面有 listen 子节点时返回 true。
 */
bool readBridge(const std::string &text, BridgeSettings *out) {
    if (!(out)) {                                      // 没有地方可写
        return false;
    }
    *out = BridgeSettings();                         // 先清掉调用者可能留下的旧值
    simfw::xml::Document doc;                        // 解析后的文档
    if (!(simfw::xml::parse(text, &doc, &out->error))) {  // 标签不配对等语法错误走这里
        return false;
    }
    const simfw::xml::Node *listen = doc.root.child("listen");  // 只找根的直接子节点
    if (!(listen)) {
        out->error = "缺少 listen";                  // 语法对，但结构不符合这份配置
        return false;
    }
    out->port = static_cast<int>(listen->attrInt("port", 6000));  // 属性不是整数时用 6000
    out->enabled = listen->attrBool("enabled", false);            // 属性不是布尔时用 false
    out->peer = doc.root.pathAttr("peer", "name");                // 沿着 peer 取 name 属性
    out->note = doc.root.pathText("note");                        // 沿着 note 取正文
    return true;
}

/**
 * @brief 把桥接配置写成一段 XML 文字。
 * @param settings 要写出的端口、开关、对端名字和备注。
 * @return 不带换行美化的 XML 文字，方便测试整段比较。
 */
std::string writeBridge(const BridgeSettings &settings) {
    simfw::xml::Document doc = simfw::xml::Document::create("bridge");  // 根节点名叫 bridge
    doc.root.addChild("listen")                                          // 增加 listen 子节点
        .setAttrInt("port", settings.port)                               // 端口写成整数属性
        .setAttrBool("enabled", settings.enabled);                       // 开关写成布尔属性
    doc.root.addChild("peer").setAttr("name", settings.peer);            // 对端名字放在属性里
    doc.root.addChild("note").setText(settings.note);                    // 备注放在节点正文里
    return doc.toString(false);                                          // false 表示不额外缩进换行
}

}  // namespace

/**
 * @brief 先按结构写出 XML，再读回来，字段应和写进去的一样。
 */
TEST(Xml, UsageExample) {
    BridgeSettings settings;         // 准备一份要写出的配置
    settings.port = 6100;            // 不用默认端口，方便确认真的读到了
    settings.enabled = true;
    settings.peer = "显控";          // 中文放在属性里
    settings.note = "你好";          // 中文放在正文里
    const std::string text = writeBridge(settings);  // 变成 XML 文字

    BridgeSettings back;                              // 读回来的结果放这里
    ASSERT_TRUE(readBridge(text, &back)) << back.error;  // 刚写出的文字必须能读回
    EXPECT_EQ(6100, back.port);                       // 端口属性
    EXPECT_TRUE(back.enabled);                        // 开关属性
    EXPECT_EQ(std::string("显控"), back.peer);        // 属性里的中文
    EXPECT_EQ(std::string("你好"), back.note);        // 正文里的中文
}
