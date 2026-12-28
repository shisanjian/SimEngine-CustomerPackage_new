/**
 * @file XmlTest.cpp
 * @brief 把 simfw::xml 的解析、构造和失败原因固定下来。
 *
 * 断言放在 TEST 里面。写到子函数里的 ASSERT_* 只会离开子函数，不会结束整条用例。
 */

#include "simfw/Xml.h"  // 被测的 parse、loadFile、saveFile 和 Document

#include <gtest/gtest.h>  // TEST、ASSERT_*、EXPECT_*

#include <cstdio>   // std::remove，用完后删掉临时文件
#include <string>   // XML 文字和错误原因

/**
 * @brief 读取元素、属性和转义字符。
 *
 * &amp; 在属性里应还原成 &。&lt; 和 &gt; 在正文里应还原成尖括号。
 * 属性不存在时，attrInt 返回调用者给的默认值。
 */
TEST(Xml, ReadsElementsAttributesAndEntities) {
    const std::string text =                               // 一份包含声明、属性和转义的文档
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<bridge>\n"
        "  <listen port=\"6100\" enabled=\"yes\" gain=\"1.5\"/>\n"
        "  <peer name=\"a&amp;b\">&lt;显控&gt;</peer>\n"   // &amp; 和 &lt; &gt; 需要还原
        "  <count>12</count>\n"
        "</bridge>\n";

    simfw::xml::Document doc;
    std::string err;
    ASSERT_TRUE(simfw::xml::parse(text, &doc, &err)) << err;          // 文档必须能解析
    EXPECT_EQ(std::string("bridge"), doc.root.name);                  // 根节点名字是 bridge

    const simfw::xml::Node *listen = doc.root.child("listen");        // 找直接子节点 listen
    ASSERT_NE(nullptr, listen);                                       // 没有这个节点就不要读属性
    EXPECT_EQ(static_cast<long long>(6100), listen->attrInt("port", 0));       // 整数属性
    EXPECT_TRUE(listen->attrBool("enabled", false));                            // yes 应读成真
    EXPECT_DOUBLE_EQ(1.5, listen->attrDouble("gain", 0.0));                     // 小数属性
    EXPECT_EQ(static_cast<long long>(0), listen->attrInt("missing", 0));        // 没有的属性用默认值 0

    const simfw::xml::Node *peer = doc.root.path("peer");             // 按路径找 peer
    ASSERT_NE(nullptr, peer);
    EXPECT_EQ(std::string("a&b"), peer->attr("name"));                // &amp; 还原成 &
    EXPECT_EQ(std::string("<显控>"), peer->text());                   // 转义后的正文还原成尖括号加中文
    EXPECT_EQ(std::string("12"), doc.root.pathText("count"));         // 按路径取 count 的正文
    const simfw::xml::Node *count = doc.root.path("count");
    ASSERT_NE(nullptr, count);
    EXPECT_EQ(static_cast<long long>(12), count->textInt(0));         // 正文 "12" 转成整数 12
}

/**
 * @brief 注释和 CDATA 的处理：整理后的正文去掉注释，原始正文仍能看到 CDATA 里的内容。
 */
TEST(Xml, KeepsCommentAndCDataOutOfTrimmedText) {
    const std::string text = "<a>  hi <!--隐藏--> <![CDATA[1<2]]> </a>";  // 注释和 CDATA 混在正文里
    simfw::xml::Document doc;
    std::string err;
    ASSERT_TRUE(simfw::xml::parse(text, &doc, &err)) << err;
    EXPECT_EQ(std::string("hi  1<2"), doc.root.text());              // 整理后去掉注释，保留 CDATA 里的 1<2
    EXPECT_NE(std::string::npos, doc.root.rawText().find("1<2"));   // 未整理的原文里也能找到这段
}

/**
 * @brief 结束标签不对、带 DTD、根后面还有节点，这三种都应失败。
 */
TEST(Xml, RejectsMismatchDoctypeAndTrailingJunk) {
    simfw::xml::Document doc;
    std::string err;
    EXPECT_FALSE(simfw::xml::parse("<a></b>", &doc, &err));          // 开始是 a，结束却是 b
    EXPECT_NE(std::string::npos, err.find("结束标签"));              // 原因里说明结束标签不对

    EXPECT_FALSE(simfw::xml::parse("<!DOCTYPE a><a/>", &doc, &err)); // 这份解析器不接受文档类型声明
    EXPECT_NE(std::string::npos, err.find("DTD"));

    EXPECT_FALSE(simfw::xml::parse("<a/><b/>", &doc, &err));         // 一个文档只能有一个根，b 是多余的
    EXPECT_NE(std::string::npos, err.find("多余"));
}

/**
 * @brief 用代码造一棵树，写成文字后再解析回来，然后删掉子节点。
 */
TEST(Xml, BuilderRoundTrip) {
    simfw::xml::Document doc = simfw::xml::Document::create("config");  // 根节点名叫 config
    doc.root.addChild("item").setAttr("id", "1").setText("你好");       // 子节点带属性和中文正文
    const std::string text = doc.toString(false);                       // 收成一行文字
    EXPECT_NE(std::string::npos, text.find("<item id=\"1\">你好</item>"));  // 文字里应有这个节点

    simfw::xml::Document back;
    std::string err;
    ASSERT_TRUE(simfw::xml::parse(text, &back, &err)) << err;           // 刚生成的文字必须能再解析
    const simfw::xml::Node *item = back.root.child("item");
    ASSERT_NE(nullptr, item);
    EXPECT_EQ(std::string("1"), item->attr("id"));                      // 属性还在
    EXPECT_EQ(std::string("你好"), item->text());                       // 中文正文还在
    EXPECT_TRUE(back.root.removeChild("item"));                         // 按名字删掉这个子节点
    EXPECT_EQ(nullptr, back.root.child("item"));                        // 删完后再找应为空
}

/**
 * @brief 文件不存在时，loadFile 失败，原因里说明打不开。
 */
TEST(Xml, MissingFile) {
    simfw::xml::Document doc;
    std::string err;
    EXPECT_FALSE(simfw::xml::loadFile("this-file-should-not-exist-gtest.xml", &doc, &err));
    EXPECT_NE(std::string::npos, err.find("打不开"));
}

/**
 * @brief 把文档存到文件，再从文件读回来，然后删除这个临时文件。
 */
TEST(Xml, SaveAndLoadFile) {
    const std::string path = "xml_gtest_roundtrip.xml";                 // 写在当前工作目录
    simfw::xml::Document doc = simfw::xml::Document::create("root");    // 根节点名叫 root
    doc.root.addChild("n").setAttrInt("v", 3);                          // 子节点 n，整数属性 v=3
    std::string err;
    ASSERT_TRUE(doc.saveFile(path, &err, true)) << err;                 // true 表示写出时带缩进

    simfw::xml::Document back;
    ASSERT_TRUE(simfw::xml::loadFile(path, &back, &err)) << err;        // 再从同一路径读入
    const simfw::xml::Node *node = back.root.child("n");
    ASSERT_NE(nullptr, node);
    EXPECT_EQ(static_cast<long long>(3), node->attrInt("v", 0));        // 属性值仍是 3
    (void)std::remove(path.c_str());                                          // 删掉临时文件
}
