#pragma once

/**
 * @file Xml.h
 * @brief 框架级 XML 解析和构造（header-only）。插件和其它库直接包含本头文件即可。
 *
 * 仿真模块 NED 里的 xml()/xmldoc() 仍由 MinimalEnv 处理。本文件给插件自己的配置、
 * 报文和交换文件用，不依赖 OMNeT。
 *
 * 支持：元素、属性、文本、注释、CDATA、xml 声明、自闭合标签、五个命名实体和数字实体。
 * 不支持：DTD、外部实体、命名空间展开。标签和属性名按原文匹配，前缀留在名字里。
 * 输入按调用方给出的字节处理，请使用 UTF-8。嵌套最多 64 层。
 *
 * 用法：
 *   std::string err;
 *   simfw::xml::Document doc;
 *   simfw::xml::loadFile("config/bridge.xml", &doc, &err);
 *   const simfw::xml::Node *listen = doc.root.child("listen");
 *   int port = listen ? static_cast<int>(listen->attrInt("port", 6000)) : 6000;
 *
 *   simfw::xml::Document built = simfw::xml::Document::create("config");
 *   built.root.addChild("item").setAttr("id", "1").setText("你好");
 *   std::string text = built.toString();
 *
 * addChild 返回的引用，在同一个父节点再次 addChild 之前有效。
 * 链式 setAttr / setText 作用在刚添加的那个子节点上。
 *
 * 能编译的完整调用在 src/tests/test_gtest_xml/XmlExample.cpp。
 */

#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace simfw {
namespace xml {

struct Node {
    /** @brief 节点种类。元素才有名字、属性和子节点。 */
    enum Kind { Element, Text, Comment, CData };

    Kind kind;                                         ///< 节点种类
    std::string name;                                  ///< 元素标签，含前缀
    std::string value;                                 ///< 文本、注释或 CDATA 的内容
    std::vector<std::pair<std::string, std::string> > attrs;  ///< 属性，保持写入顺序
    std::vector<Node> children;                        ///< 子节点，含文本和注释

    Node(void) : kind(Element) {}

    bool isElement(void) const { return kind == Element; }

    /** @brief 去掉首尾空白。中间的空白保留。 */
    static std::string trim(const std::string &text) {
        std::size_t begin = 0;
        std::size_t end = text.size();
        while ((begin < end) && (isSpace(text[begin]))) {
            ++begin;
        }
        while ((end > begin) && (isSpace(text[end - 1]))) {
            --end;
        }
        return text.substr(begin, end - begin);
    }

    /** @brief 第一个同名元素子节点。没有则返回空。 */
    const Node *child(const std::string &tag) const {
        for (std::size_t i = 0; i < children.size(); ++i) {
            if ((children[i].kind == Element) && (children[i].name == tag)) {
                return &children[i];
            }
        }
        return nullptr;
    }
    Node *child(const std::string &tag) {
        for (std::size_t i = 0; i < children.size(); ++i) {
            if ((children[i].kind == Element) && (children[i].name == tag)) {
                return &children[i];
            }
        }
        return nullptr;
    }

    /** @brief 全部同名元素子节点。指针在父节点再添加子节点后失效。 */
    std::vector<const Node *> childrenNamed(const std::string &tag) const {
        std::vector<const Node *> out;
        for (std::size_t i = 0; i < children.size(); ++i) {
            if ((children[i].kind == Element) && (children[i].name == tag)) {
                out.push_back(&children[i]);
            }
        }
        return out;
    }

    /** @brief 全部元素子节点，跳过文本和注释。 */
    std::vector<const Node *> elements(void) const {
        std::vector<const Node *> out;
        for (std::size_t i = 0; i < children.size(); ++i) {
            if (children[i].kind == Element) {
                out.push_back(&children[i]);
            }
        }
        return out;
    }

    /**
     * @brief 按 a/b/c 找子孙元素。空路径返回自己。
     * 每一段取第一个同名子元素。找不到返回空。
     */
    const Node *path(const std::string &expr) const {
        const Node *cur = this;
        std::size_t i = 0;
        while ((cur) && (i < expr.size())) {
            if (expr[i] == '/') {
                ++i;
                continue;
            }
            std::size_t j = i;
            while ((j < expr.size()) && (expr[j] != '/')) {
                ++j;
            }
            cur = cur->child(expr.substr(i, j - i));
            i = j;
        }
        return cur;
    }
    Node *path(const std::string &expr) {
        Node *cur = this;
        std::size_t i = 0;
        while ((cur) && (i < expr.size())) {
            if (expr[i] == '/') {
                ++i;
                continue;
            }
            std::size_t j = i;
            while ((j < expr.size()) && (expr[j] != '/')) {
                ++j;
            }
            cur = cur->child(expr.substr(i, j - i));
            i = j;
        }
        return cur;
    }

    /** @brief 属性原文。没有该属性时返回 def。 */
    std::string attr(const std::string &key, const std::string &def = std::string()) const {
        for (std::size_t i = 0; i < attrs.size(); ++i) {
            if (attrs[i].first == key) {
                return attrs[i].second;
            }
        }
        return def;
    }
    bool hasAttr(const std::string &key) const {
        for (std::size_t i = 0; i < attrs.size(); ++i) {
            if (attrs[i].first == key) {
                return true;
            }
        }
        return false;
    }
    /** @brief 属性按十进制整数读取。缺失或不是整数时返回 def。 */
    long long attrInt(const std::string &key, long long def = 0) const {
        if (!(hasAttr(key))) {
            return def;
        }
        return parseInt(attr(key), def);
    }
    /** @brief 属性按小数读取。缺失或不是数字时返回 def。 */
    double attrDouble(const std::string &key, double def = 0.0) const {
        if (!(hasAttr(key))) {
            return def;
        }
        return parseDouble(attr(key), def);
    }
    /**
     * @brief 属性按布尔读取。
     * true/false、1/0、yes/no 不区分大小写。其它文字返回 def。
     */
    bool attrBool(const std::string &key, bool def = false) const {
        if (!(hasAttr(key))) {
            return def;
        }
        return parseBool(attr(key), def);
    }

    /** @brief 直接子文本和 CDATA 拼在一起，含原来的空白。不含孙节点。 */
    std::string rawText(void) const {
        std::string out;
        for (std::size_t i = 0; i < children.size(); ++i) {
            if ((children[i].kind == Text) || (children[i].kind == CData)) {
                out += children[i].value;
            }
        }
        return out;
    }
    /** @brief rawText 去掉首尾空白。配置项通常用这个。 */
    std::string text(void) const { return trim(rawText()); }
    long long textInt(long long def = 0) const { return parseInt(text(), def); }
    double textDouble(double def = 0.0) const { return parseDouble(text(), def); }
    bool textBool(bool def = false) const { return parseBool(text(), def); }

    /** @brief 路径指向的元素文本。路径不存在时返回 def。 */
    std::string pathText(const std::string &expr, const std::string &def = std::string()) const {
        const Node *node = path(expr);
        return node ? node->text() : def;
    }
    /** @brief 路径指向的元素属性。路径或属性不存在时返回 def。 */
    std::string pathAttr(const std::string &expr, const std::string &key,
                         const std::string &def = std::string()) const {
        const Node *node = path(expr);
        return node ? node->attr(key, def) : def;
    }

    /** @brief 写上或替换属性，保持第一次出现的位置。 */
    Node &setAttr(const std::string &key, const std::string &val) {
        for (std::size_t i = 0; i < attrs.size(); ++i) {
            if (attrs[i].first == key) {
                attrs[i].second = val;
                return *this;
            }
        }
        attrs.push_back(std::make_pair(key, val));
        return *this;
    }
    Node &setAttrInt(const std::string &key, long long val) {
        std::ostringstream oss;
        oss << val;
        return setAttr(key, oss.str());
    }
    Node &setAttrDouble(const std::string &key, double val) {
        char buf[64];
        (void)std::snprintf(buf, sizeof(buf), "%.15g", val);
        return setAttr(key, buf);
    }
    Node &setAttrBool(const std::string &key, bool val) {
        return setAttr(key, val ? "true" : "false");
    }
    Node &removeAttr(const std::string &key) {
        for (std::size_t i = 0; i < attrs.size(); ++i) {
            if (attrs[i].first == key) {
                attrs.erase(attrs.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        }
        return *this;
    }

    /**
     * @brief 添加元素子节点，返回这个新节点。
     * 返回的引用在同一个父节点再次 addChild 之前有效。
     */
    Node &addChild(const std::string &tag) {
        Node child;
        child.kind = Element;
        child.name = tag;
        children.push_back(child);
        return children.back();
    }
    /** @brief 追加一段文本，不删掉已有的文本和子元素。 */
    Node &addText(const std::string &text) {
        Node child;
        child.kind = Text;
        child.value = text;
        children.push_back(child);
        return *this;
    }
    Node &addComment(const std::string &text) {
        Node child;
        child.kind = Comment;
        child.value = text;
        children.push_back(child);
        return *this;
    }
    Node &addCData(const std::string &text) {
        Node child;
        child.kind = CData;
        child.value = text;
        children.push_back(child);
        return *this;
    }
    /** @brief 换成这一段文本。元素子节点和注释保留。 */
    Node &setText(const std::string &text) {
        std::vector<Node> kept;
        for (std::size_t i = 0; i < children.size(); ++i) {
            if ((children[i].kind != Text) && (children[i].kind != CData)) {
                kept.push_back(children[i]);
            }
        }
        children.swap(kept);
        if (!(text.empty())) {
            addText(text);
        }
        return *this;
    }
    /** @brief 删掉第一个同名元素子节点。没有则返回 false。 */
    bool removeChild(const std::string &tag) {
        for (std::size_t i = 0; i < children.size(); ++i) {
            if ((children[i].kind == Element) && (children[i].name == tag)) {
                children.erase(children.begin() + static_cast<std::ptrdiff_t>(i));
                return true;
            }
        }
        return false;
    }
    void clearChildren(void) { children.clear(); }

private:
    static bool isSpace(unsigned char c) {
        return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\r');
    }
    static bool isSpace(char c) { return isSpace(static_cast<unsigned char>(c)); }

    static long long parseInt(const std::string &text, long long def) {
        const std::string s = trim(text);
        if (s.empty()) {
            return def;
        }
        char *end = nullptr;
        const long long value = std::strtoll(s.c_str(), &end, 10);
        if ((!(end)) || (end == s.c_str()) || (*end != '\0')) {
            return def;
        }
        return value;
    }
    static double parseDouble(const std::string &text, double def) {
        const std::string s = trim(text);
        if (s.empty()) {
            return def;
        }
        char *end = nullptr;
        const double value = std::strtod(s.c_str(), &end);
        if ((!(end)) || (end == s.c_str()) || (*end != '\0')) {
            return def;
        }
        return value;
    }
    static bool parseBool(const std::string &text, bool def) {
        std::string s = trim(text);
        for (std::size_t i = 0; i < s.size(); ++i) {
            s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
        }
        if ((s == "true") || (s == "1") || (s == "yes")) {
            return true;
        }
        if ((s == "false") || (s == "0") || (s == "no")) {
            return false;
        }
        return def;
    }
};

/** @brief 一份 XML 文档。root 是唯一的根元素。 */
struct Document {
    std::string version;   ///< 声明里的版本。空字符串表示写出时不带声明。
    std::string encoding;  ///< 声明里的编码名。本库不按它转码。
    Node root;             ///< 根元素

    Document(void) : version("1.0"), encoding("UTF-8") {}

    /** @brief 新建一份只有根元素的文档。 */
    static Document create(const std::string &rootName) {
        Document doc;
        doc.root.kind = Node::Element;
        doc.root.name = rootName;
        return doc;
    }

    /** @brief 写成文本。pretty 为 true 时按元素换行缩进。 */
    std::string toString(bool pretty = true) const;
    /** @brief 写成文件。打不开或写失败时 err 里有原因。 */
    bool saveFile(const std::string &path, std::string *err, bool pretty = true) const;
};

namespace detail {

inline bool isNameStart(unsigned char c) {
    return (std::isalpha(c)) || (c == '_') || (c == ':') || (c >= 128);
}
inline bool isNameChar(unsigned char c) {
    return (isNameStart(c)) || (std::isdigit(c)) || (c == '-') || (c == '.');
}
inline bool isSpace(unsigned char c) {
    return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\r');
}

inline void appendCodePoint(std::string *out, unsigned long cp) {
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>((0xC0) | ((cp) >> (6))));
        out->push_back(static_cast<char>((0x80) | ((cp) & (0x3F))));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>((0xE0) | ((cp) >> (12))));
        out->push_back(static_cast<char>((0x80) | (((cp) >> (6)) & (0x3F))));
        out->push_back(static_cast<char>((0x80) | ((cp) & (0x3F))));
    } else {
        out->push_back(static_cast<char>((0xF0) | ((cp) >> (18))));
        out->push_back(static_cast<char>((0x80) | (((cp) >> (12)) & (0x3F))));
        out->push_back(static_cast<char>((0x80) | (((cp) >> (6)) & (0x3F))));
        out->push_back(static_cast<char>((0x80) | ((cp) & (0x3F))));
    }
}

inline void appendEscaped(std::string *out, const std::string &text, bool attr) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '&') {
            out->append("&amp;");
        } else if (c == '<') {
            out->append("&lt;");
        } else if (c == '>') {
            out->append("&gt;");
        } else if ((attr) && (c == '"')) {
            out->append("&quot;");
        } else {
            out->push_back(c);
        }
    }
}

inline void appendComment(std::string *out, const std::string &text) {
    std::string safe;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((text[i] == '-') && (i + 1 < text.size()) && (text[i + 1] == '-')) {
            safe.append("- -");
            ++i;
        } else {
            safe.push_back(text[i]);
        }
    }
    if ((!(safe.empty())) && (safe[safe.size() - 1] == '-')) {
        safe.push_back(' ');
    }
    out->append("<!--");
    out->append(safe);
    out->append("-->");
}

inline void appendCData(std::string *out, const std::string &text) {
    out->append("<![CDATA[");
    for (std::size_t i = 0; i < text.size(); ++i) {
        if ((i + 2 < text.size()) && (text[i] == ']') && (text[i + 1] == ']') && (text[i + 2] == '>')) {
            out->append("]]]]><![CDATA[>");
            i += 2;
        } else {
            out->push_back(text[i]);
        }
    }
    out->append("]]>");
}

inline bool whitespaceOnly(const Node &node) {
    if (node.kind != Node::Text) {
        return false;
    }
    for (std::size_t i = 0; i < node.value.size(); ++i) {
        if (!(isSpace(static_cast<unsigned char>(node.value[i])))) {
            return false;
        }
    }
    return true;
}

inline bool hasSignificantText(const Node &node) {
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        const Node &child = node.children[i];
        if (child.kind == Node::CData) {
            return true;
        }
        if ((child.kind == Node::Text) && (!(whitespaceOnly(child)))) {
            return true;
        }
    }
    return false;
}

inline bool hasPayload(const Node &node) {
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        if (!(whitespaceOnly(node.children[i]))) {
            return true;
        }
    }
    return false;
}

inline void appendIndent(std::string *out, int indent) {
    for (int i = 0; i < indent; ++i) {
        out->push_back(' ');
    }
}

inline void writeNode(const Node &node, std::string *out, int indent, bool pretty) {
    if (node.kind == Node::Text) {
        appendEscaped(out, node.value, false);
        return;
    }
    if (node.kind == Node::Comment) {
        if ((pretty) && (indent >= 0)) {
            appendIndent(out, indent);
        }
        appendComment(out, node.value);
        return;
    }
    if (node.kind == Node::CData) {
        if ((pretty) && (indent >= 0)) {
            appendIndent(out, indent);
        }
        appendCData(out, node.value);
        return;
    }
    if ((pretty) && (indent >= 0)) {
        appendIndent(out, indent);
    }
    out->push_back('<');
    out->append(node.name);
    for (std::size_t i = 0; i < node.attrs.size(); ++i) {
        out->push_back(' ');
        out->append(node.attrs[i].first);
        out->append("=\"");
        appendEscaped(out, node.attrs[i].second, true);
        out->push_back('"');
    }
    // 紧凑写出保留空白文本。美化时，只有空白的元素写成自闭合标签。
    if ((node.children.empty()) || ((pretty) && (!(hasPayload(node))))) {
        out->append("/>");
        return;
    }
    out->push_back('>');
    if ((pretty) && (!(hasSignificantText(node)))) {
        out->push_back('\n');
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (whitespaceOnly(node.children[i])) {
                continue;
            }
            writeNode(node.children[i], out, indent + 2, true);
            out->push_back('\n');
        }
        appendIndent(out, indent);
    } else {
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            writeNode(node.children[i], out, -1, false);
        }
    }
    out->append("</");
    out->append(node.name);
    out->push_back('>');
}

class Parser {
public:
    Parser(const std::string &src, std::string *err) : text_(src), i_(0), error_(err), depth_(0) {
        if (error_) {
            error_->clear();
        }
    }

    bool parse(Document *out) {
        if (!(out)) {
            return fail("输出指针为空");
        }
        Document doc;
        if (startsWith("\xEF\xBB\xBF")) {
            i_ += 3;
        }
        skipWs();
        if ((startsWith("<?xml")) && ((i_ + 5 >= text_.size()) || (isSpace(at(i_ + 5))) || (text_[i_ + 5] == '?'))) {
            if (!(parseDeclaration(&doc))) {
                return false;
            }
        }
        if (!(skipMisc())) {
            return false;
        }
        if ((i_ >= text_.size()) || (text_[i_] != '<')) {
            return fail("缺少根元素");
        }
        if (!(parseElement(&doc.root))) {
            return false;
        }
        if (!(skipMisc())) {
            return false;
        }
        if (i_ != text_.size()) {
            return fail("结尾有多余内容");
        }
        *out = doc;
        return true;
    }

private:
    static const int kMaxDepth = 64;

    bool fail(const std::string &message) {
        if (error_) {
            std::ostringstream oss;
            oss << "XML: " << message << "（第 " << lineOf() << " 行）";
            *error_ = oss.str();
        }
        return false;
    }

    std::size_t lineOf(void) const {
        std::size_t line = 1;
        for (std::size_t k = 0; (k < i_) && (k < text_.size()); ++k) {
            if (text_[k] == '\n') {
                ++line;
            }
        }
        return line;
    }

    char at(std::size_t index) const { return index < text_.size() ? text_[index] : '\0'; }

    bool startsWith(const char *literal) const {
        for (std::size_t n = 0; literal[n] != '\0'; ++n) {
            if ((i_ + n >= text_.size()) || (text_[i_ + n] != literal[n])) {
                return false;
            }
        }
        return true;
    }

    void skipWs(void) {
        while ((i_ < text_.size()) && (isSpace(static_cast<unsigned char>(text_[i_])))) {
            ++i_;
        }
    }

    bool parseName(std::string *name) {
        if ((i_ >= text_.size()) || (!(isNameStart(static_cast<unsigned char>(text_[i_]))))) {
            return fail("标签或属性名无效");
        }
        const std::size_t begin = i_;
        ++i_;
        while ((i_ < text_.size()) && (isNameChar(static_cast<unsigned char>(text_[i_])))) {
            ++i_;
        }
        *name = text_.substr(begin, i_ - begin);
        return true;
    }

    bool appendEntity(std::string *out) {
        if ((i_ >= text_.size()) || (text_[i_] != '&')) {
            return fail("实体无效");
        }
        ++i_;
        if ((i_ < text_.size()) && (text_[i_] == '#')) {
            ++i_;
            unsigned long cp = 0;
            int digits = 0;
            if ((i_ < text_.size()) && ((text_[i_] == 'x') || (text_[i_] == 'X'))) {
                ++i_;
                while ((i_ < text_.size()) && (std::isxdigit(static_cast<unsigned char>(text_[i_]))) && (digits < 6)) {
                    const unsigned char h = static_cast<unsigned char>(text_[i_]);
                    unsigned value = 0;
                    if ((h >= '0') && (h <= '9')) {
                        value = static_cast<unsigned>(h - '0');
                    } else if ((h >= 'a') && (h <= 'f')) {
                        value = static_cast<unsigned>(h - 'a' + 10);
                    } else {
                        value = static_cast<unsigned>(h - 'A' + 10);
                    }
                    cp = cp * 16 + value;
                    ++i_;
                    ++digits;
                }
            } else {
                while ((i_ < text_.size()) && (std::isdigit(static_cast<unsigned char>(text_[i_]))) && (digits < 7)) {
                    cp = cp * 10 + static_cast<unsigned long>((static_cast<unsigned char>(text_[i_])) - ('0'));
                    ++i_;
                    ++digits;
                }
            }
            if ((digits == 0) || (i_ >= text_.size()) || (text_[i_] != ';')) {
                return fail("数字实体无效");
            }
            ++i_;
            if ((cp == 0) || (cp > 0x10FFFF) || ((cp >= 0xD800) && (cp <= 0xDFFF))) {
                return fail("数字实体超出范围");
            }
            appendCodePoint(out, cp);
            return true;
        }
        std::string name;
        while ((i_ < text_.size()) && (std::isalpha(static_cast<unsigned char>(text_[i_])))) {
            name.push_back(text_[i_]);
            ++i_;
        }
        if ((name.empty()) || (i_ >= text_.size()) || (text_[i_] != ';')) {
            return fail("实体没有结束");
        }
        ++i_;
        if (name == "lt") {
            out->push_back('<');
        } else if (name == "gt") {
            out->push_back('>');
        } else if (name == "amp") {
            out->push_back('&');
        } else if (name == "quot") {
            out->push_back('"');
        } else if (name == "apos") {
            out->push_back('\'');
        } else {
            return fail("未知实体 " + name);
        }
        return true;
    }

    bool parseQuoted(std::string *out) {
        if ((i_ >= text_.size()) || ((text_[i_] != '"') && (text_[i_] != '\''))) {
            return fail("属性值没有引号");
        }
        const char quote = text_[i_];
        ++i_;
        while ((i_ < text_.size()) && (text_[i_] != quote)) {
            if (text_[i_] == '<') {
                return fail("属性值里不能有 <");
            }
            if (text_[i_] == '&') {
                if (!(appendEntity(out))) {
                    return false;
                }
            } else {
                out->push_back(text_[i_]);
                ++i_;
            }
        }
        if (i_ >= text_.size()) {
            return fail("属性值没有结束");
        }
        ++i_;
        return true;
    }

    bool parseAttribute(std::vector<std::pair<std::string, std::string> > *attrs) {
        std::string key;
        if (!(parseName(&key))) {
            return false;
        }
        skipWs();
        if ((i_ >= text_.size()) || (text_[i_] != '=')) {
            return fail("属性缺少等号");
        }
        ++i_;
        skipWs();
        std::string val;
        if (!(parseQuoted(&val))) {
            return false;
        }
        for (std::size_t n = 0; n < attrs->size(); ++n) {
            if ((*attrs)[n].first == key) {
                return fail("属性重复");
            }
        }
        attrs->push_back(std::make_pair(key, val));
        return true;
    }

    bool parseDeclaration(Document *doc) {
        i_ += 5;
        std::vector<std::pair<std::string, std::string> > attrs;
        while (1) {
            skipWs();
            if (startsWith("?>")) {
                i_ += 2;
                break;
            }
            if ((i_ >= text_.size()) || (!(isNameStart(static_cast<unsigned char>(text_[i_]))))) {
                return fail("xml 声明没有结束");
            }
            if (!(parseAttribute(&attrs))) {
                return false;
            }
        }
        for (std::size_t n = 0; n < attrs.size(); ++n) {
            if ((attrs[n].first == "version") && (!(attrs[n].second.empty()))) {
                doc->version = attrs[n].second;
            } else if ((attrs[n].first == "encoding") && (!(attrs[n].second.empty()))) {
                doc->encoding = attrs[n].second;
            } else {
                /* 其余情况保持原处理 */
            }
        }
        return true;
    }

    bool parseComment(std::string *out) {
        i_ += 4;
        while (i_ + 2 < text_.size()) {
            if ((text_[i_] == '-') && (text_[i_ + 1] == '-')) {
                if (text_[i_ + 2] == '>') {
                    i_ += 3;
                    return true;
                }
                return fail("注释里不能有 --");
            }
            out->push_back(text_[i_]);
            ++i_;
        }
        return fail("注释没有结束");
    }

    bool parseCData(std::string *out) {
        i_ += 9;
        while (i_ + 2 < text_.size()) {
            if ((text_[i_] == ']') && (text_[i_ + 1] == ']') && (text_[i_ + 2] == '>')) {
                i_ += 3;
                return true;
            }
            out->push_back(text_[i_]);
            ++i_;
        }
        return fail("CDATA 没有结束");
    }

    bool skipPi(void) {
        i_ += 2;
        while (i_ + 1 < text_.size()) {
            if ((text_[i_] == '?') && (text_[i_ + 1] == '>')) {
                i_ += 2;
                return true;
            }
            ++i_;
        }
        return fail("处理指令没有结束");
    }

    bool skipMisc(void) {
        while (1) {
            skipWs();
            if (i_ >= text_.size()) {
                return true;
            }
            if (startsWith("<!--")) {
                std::string ignored;
                if (!(parseComment(&ignored))) {
                    return false;
                }
                continue;
            }
            if (startsWith("<?")) {
                if (!(skipPi())) {
                    return false;
                }
                continue;
            }
            if (startsWith("<!")) {
                return fail("不支持 DTD");
            }
            return true;
        }
    }

    bool parseElement(Node *node) {
        if (depth_ >= kMaxDepth) {
            return fail("嵌套太深");
        }
        if ((i_ >= text_.size()) || (text_[i_] != '<')) {
            return fail("缺少元素");
        }
        ++i_;
        node->kind = Node::Element;
        node->children.clear();
        node->attrs.clear();
        node->value.clear();
        if (!(parseName(&node->name))) {
            return false;
        }
        while (1) {
            skipWs();
            if ((i_ < text_.size()) && (text_[i_] == '>')) {
                ++i_;
                break;
            }
            if ((i_ + 1 < text_.size()) && (text_[i_] == '/') && (text_[i_ + 1] == '>')) {
                i_ += 2;
                return true;
            }
            if ((i_ >= text_.size()) || (!(isNameStart(static_cast<unsigned char>(text_[i_]))))) {
                return fail("元素没有结束");
            }
            if (!(parseAttribute(&node->attrs))) {
                return false;
            }
        }
        ++depth_;
        bool closed = false;
        while (!(closed)) {
            if (i_ >= text_.size()) {
                return fail("元素没有结束");
            }
            if (startsWith("</")) {
                i_ += 2;
                std::string endName;
                if (!(parseName(&endName))) {
                    return false;
                }
                skipWs();
                if ((i_ >= text_.size()) || (text_[i_] != '>')) {
                    return fail("结束标签没有收尾");
                }
                ++i_;
                if (endName != node->name) {
                    return fail("结束标签不匹配");
                }
                closed = true;
            } else if (startsWith("<!--")) {
                Node child;
                child.kind = Node::Comment;
                if (!(parseComment(&child.value))) {
                    return false;
                }
                node->children.push_back(child);
            } else if (startsWith("<![CDATA[")) {
                Node child;
                child.kind = Node::CData;
                if (!(parseCData(&child.value))) {
                    return false;
                }
                node->children.push_back(child);
            } else if (startsWith("<?")) {
                if (!(skipPi())) {
                    return false;
                }
            } else if (startsWith("<!")) {
                return fail("不支持 DTD");
            } else if (text_[i_] == '<') {
                Node child;
                if (!(parseElement(&child))) {
                    return false;
                }
                node->children.push_back(child);
            } else {
                std::string text;
                while ((i_ < text_.size()) && (text_[i_] != '<')) {
                    if (text_[i_] == '&') {
                        if (!(appendEntity(&text))) {
                            return false;
                        }
                    } else {
                        text.push_back(text_[i_]);
                        ++i_;
                    }
                }
                if (!(text.empty())) {
                    Node child;
                    child.kind = Node::Text;
                    child.value = text;
                    node->children.push_back(child);
                }
            }
        }
        --depth_;
        return true;
    }

    std::string text_;
    std::size_t i_;
    std::string *error_;
    int depth_;
};

}  // namespace detail

inline std::string Document::toString(bool pretty) const {
    std::string out;
    if (!(version.empty())) {
        out.append("<?xml version=\"");
        detail::appendEscaped(&out, version, true);
        out.append("\" encoding=\"");
        detail::appendEscaped(&out, encoding, true);
        out.append("\"?>");
        if (pretty) {
            out.push_back('\n');
        }
    }
    if (!(root.name.empty())) {
        detail::writeNode(root, &out, 0, pretty);
        if (pretty) {
            out.push_back('\n');
        }
    }
    return out;
}

inline bool Document::saveFile(const std::string &path, std::string *err, bool pretty) const {
    std::ofstream out(path.c_str(), std::ios::binary);
    if (!(out)) {
        if (err) {
            *err = "打不开 " + path;
        }
        return false;
    }
    const std::string text = toString(pretty);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!(out)) {
        if (err) {
            *err = "写入失败 " + path;
        }
        return false;
    }
    return true;
}

/** @brief 解析一整份 XML 文本。失败时 *err 有行号，*out 保持原样。 */
inline bool parse(const std::string &text, Document *out, std::string *err) {
    detail::Parser parser(text, err);
    return parser.parse(out);
}

/** @brief 读文件再解析。打不开时 err 说明路径。 */
inline bool loadFile(const std::string &path, Document *out, std::string *err) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!(in)) {
        if (err) {
            *err = "打不开 " + path;
        }
        return false;
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    return parse(oss.str(), out, err);
}

}  // namespace xml
}  // namespace simfw
