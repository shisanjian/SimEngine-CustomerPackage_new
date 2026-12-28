/**
 * @file MinimalEnv.cpp
 * @brief 无 GUI 的 OMNeT++ 运行环境：参数、日志、xml()/xmldoc()。
 *
 * 嵌入式宿主没有 Qtenv/Cmdenv，本类继承 cNullEnvir，补齐 NED 读 XML 所需接口。
 * SAX 实现走 opp_common 里的 DefaultSaxParser。
 */

#include "adapter/MinimalEnv.h"  // 本类声明与 XML 缓存 map
#include "engine/EngineContext.h"  // idle() 读停止/暂停标志
#include "simlogger/SimLogger.h"

#include "saxparser_default.h"  // DefaultSaxParser / SaxHandler：把 XML 流建成元素树

#include <exception>  // 解析失败转成 cRuntimeError
#include <string>

using namespace omnetpp;          // cNullEnvir、cXMLElement、cRuntimeError
using namespace omnetpp::common;  // SaxHandler、DefaultSaxParser

namespace simengine {  // 进入 simengine 命名空间
namespace adapter {  // 进入 adapter 子命名空间

namespace {  // 匿名命名空间：SAX 处理器仅本文件使用

/**
 * SAX 回调：把 XML 流建成 cXMLElement 树（逻辑对齐 OMNeT++ XMLDocCache）。
 */
class XmlSaxHandler : public SaxHandler {  // SAX 事件处理器，构建 cXMLElement 树
    cXMLElement *root_ = nullptr;       ///< 当前文档树根节点（虚拟 "/"）
    cXMLElement *current_ = nullptr;    ///< 正在写入的当前元素
    const char *sourceName_ = nullptr;  ///< 源名（文件名或 "content"），用于定位

public:  // 公开接口：SAX 回调与取树
    /**
     * @brief 构造处理器并创建虚拟根节点。
     * @param sourceName 出错时打印的来源名
     * 构造并记录源名
     */
    explicit XmlSaxHandler(const char *sourceName) : sourceName_(sourceName) {
        root_ = current_ = new cXMLElement("/", nullptr);  // 虚拟根，真正文档挂在它下面
    }  // 构造结束

    /** @brief 析构时释放尚未取出的文档树。 */
    /**
     * @brief takeTree 之后 root_ 已换成新空根，仍需释放
     */
    virtual ~XmlSaxHandler(void) override {
        delete root_;
        root_ = nullptr;
    }
    /**
     * @brief 取出整棵树并重置为新的空根。
     * @return 原 root_ 指针，调用方负责 delete
     * 交出文档树并重置为空根
     */
    cXMLElement *takeTree(void) {
        cXMLElement *tree = root_;                     // 交出去，析构不再 delete 这棵
        root_ = current_ = new cXMLElement("/", nullptr);  // 换一棵空树，防止析构 double-free
        return tree;  // 返回取出的文档树
    }  // takeTree 结束

    /**
     * @brief 开始元素：创建节点、设置属性并下钻。
     * @param name 标签名
     * @param atts 属性名值交错数组，末尾 nullptr；可为 nullptr
     * SAX 开始元素回调
     */
    virtual void startElement(const char *name, const char **atts) override {
        cXMLElement *node = new cXMLElement(name, current_);  // 挂到当前节点下
        if (parser) {  // 解析器可用
            node->setSourceLocation(sourceName_, parser->getCurrentLineNumber());  // 便于报错定位行号
        }  // 无解析器则跳过行号
        if (atts) {  // 存在属性表
            node->setAttributes(atts);  // 拷贝属性表
        }  // 无属性则跳过
        current_ = node;  // 后续文本/子元素写到这个节点
    }  // startElement 结束

    /**
     * @brief 结束元素：回退到父节点。
     * SAX 结束元素回调
     */
    virtual void endElement(const char * /*name*/) override {
        current_ = current_->getParentNode();  // 回到上一层；根的父为 nullptr 则结束文档
    }  // endElement 结束

    /**
     * @brief 追加当前节点的文本内容。
     * SAX 字符数据回调
     */
    virtual void characterData(const char *s, int len) override {
        current_->appendNodeValue(s, len);  // 文本节点拼到 nodeValue
    }  // characterData 结束

    /** @brief 忽略处理指令。 */
    /**
     * @brief 忽略 XML 处理指令
     */
    virtual void processingInstruction(const char * /*target*/, const char * /*data*/) override {}
};  // XmlSaxHandler 类结束

}  // 匿名命名空间结束

/**
 * @brief 构造最小环境并转发给 cNullEnvir。
 * @param cfg 通常是 EmptyConfig；所有权由基类管理
 */
/**
 * @brief 构造无 GUI 最小运行环境
 */
MinimalEnv::MinimalEnv(int argc, char **argv, cConfiguration *cfg)
    : cNullEnvir(argc, argv, cfg) {}

/**
 * @brief 析构时清空两类 XML 缓存，避免 cXMLElement 泄漏。
 * 析构时释放全部 XML 缓存
 */
MinimalEnv::~MinimalEnv(void) {
    flushXMLDocumentCache();       // 释放 xmldoc() 文件缓存
    flushXMLParsedContentCache();  // 释放 xml() 字符串缓存
}  // 析构结束

/**
 * @brief 接受 NED 默认参数值，缺失时抛出运行时错误。
 *
 * 嵌入式没有 omnetpp.ini，所以“有默认就用默认，没有就报错”。
 * 读取模块参数：有默认则接受，无则报错
 */
void MinimalEnv::readParameter(cPar *par) {
    if (par->containsValue()) {  // NED 已提供默认值或绑定
        par->acceptDefault();  // NED 里写了默认值或绑定了 parent.xxx
    } else {  // 无值且无默认
        throw cRuntimeError("no value for parameter %s", par->getFullPath().c_str());  // 未赋值且无默认
    }  // 参数已处理
}  // readParameter 结束

/**
 * @brief 将日志文本写入 stdout（EV / EV_INFO 等最终走到这里）。
 * 将 OMNeT++ 日志条目写入标准输出
 */
void MinimalEnv::log(cLogEntry *entry) {
    if ((!(entry)) || (!(entry->text)) || (entry->textLength <= 0)) {  // 空日志条目
        return;  // 空日志不写
    }  // 有效日志
    std::string text(entry->text, static_cast<std::size_t>(entry->textLength));
    while ((!(text.empty())) && ((text[text.size() - 1] == '\n') || (text[text.size() - 1] == '\r'))) {
        text.erase(text.size() - 1);
    }
    simlogger::LogLevel level = simlogger::LogLevel::Info;
    switch (entry->logLevel) {
    case LOGLEVEL_TRACE:
        level = simlogger::LogLevel::Trace;
        break;
    case LOGLEVEL_DEBUG:  /* 共用分支 */
    case LOGLEVEL_DETAIL:
        level = simlogger::LogLevel::Debug;
        break;
    case LOGLEVEL_INFO:
        level = simlogger::LogLevel::Info;
        break;
    case LOGLEVEL_WARN:
        level = simlogger::LogLevel::Warn;
        break;
    case LOGLEVEL_ERROR:
        level = simlogger::LogLevel::Error;
        break;
    case LOGLEVEL_FATAL:
        level = simlogger::LogLevel::Fatal;
        break;
    case LOGLEVEL_OFF:  /* 共用分支 */
    case LOGLEVEL_NOTSET:
        return;
    default:
        level = simlogger::LogLevel::Info;
        break;
    }
    std::string module;
    if (entry->sourceComponent) {
        module = entry->sourceComponent->getFullPath();
    }
    // 宿主已经 initialize 时进统一日志。测试程序没开日志时仍写 stdout，
    // 避免 log() 自己拉起写线程，进程退出时在 DLL 卸载里 join 卡住。
    if (simlogger::SimLogger::instance().isInitialized()) {
        simlogger::SimLogger::instance().log(level, simlogger::LogCategory::Model, module, text);
    } else {
        text.push_back('\n');
        (void)::fwrite(text.data(), 1, text.size(), stdout);
        (void)::fflush(stdout);
    }
}  // log 结束

/** @brief cRealTimeScheduler 每 100ms 调一次：停止、暂停或有待 flush 操作则中断 usleep。 */
bool MinimalEnv::idle(void) {
    return (isEngineStopRequested()) || (isEnginePauseRequested()) || (isEngineFlushRequested());
}

/**
 * @brief 用 SAX 解析 XML 文件并返回文档树。
 * @param filename 磁盘路径
 * 解析磁盘 XML 文件为元素树
 */
cXMLElement *MinimalEnv::parseDocument(const char *filename) {
    try {  // 捕获解析异常并转为 cRuntimeError
        XmlSaxHandler handler(filename);     // 以文件名为源名
        DefaultSaxParser parser;             // opp_common 默认 SAX
        parser.setHandler(&handler);         // 元素回调进 handler
        parser.parseFile(filename);          // 读文件
        return handler.takeTree();           // 所有权交给调用方（缓存 map）
    } catch (const std::exception &ex) {  // 解析失败
        throw cRuntimeError("%s", ex.what());  // 统一成 OMNeT 运行时错误
    }  // try-catch 结束
}  // parseDocument 结束

/**
 * @brief 用 SAX 解析 XML 字符串并返回文档树。
 * @param content NED xml("...") 内联文本
 * 解析内联 XML 字符串为元素树
 */
cXMLElement *MinimalEnv::parseContent(const char *content) {
    try {  // 捕获解析异常并转为 cRuntimeError
        XmlSaxHandler handler("content");    // 内联没有文件名，源名固定 "content"
        DefaultSaxParser parser;             // opp_common 默认 SAX 解析器
        parser.setHandler(&handler);         // 注册 SAX 回调处理器
        parser.parseContent(content);        // 解析内存字符串
        return handler.takeTree();           // 所有权交给调用方
    } catch (const std::exception &ex) {  // 解析失败
        throw cRuntimeError("%s", ex.what());  // 统一成 OMNeT 运行时错误
    }  // try-catch 结束
}  // parseContent 结束

/**
 * @brief 按 xpath 定位节点，空路径则返回文档首个子节点。
 * @param documentNode 缓存里的整棵树
 * @param xpath 可为空
 */
cXMLElement *MinimalEnv::resolveXmlPath(cXMLElement *documentNode, const char *xpath) {
    if (!(documentNode)) {  // 文档树为空
        return nullptr;  // 没有树
    }  // 文档树有效
    if ((xpath) && (xpath[0])) {  // 指定了非空 xpath
        // 无模块上下文时不做 $MODULE_NAME 等解析；普通 XPath 仍可用
        return cXMLElement::getDocumentElementByPath(documentNode, xpath, nullptr);  // 按路径查找节点
    }  // xpath 为空
    return documentNode->getFirstChild();  // 空路径：虚拟根下的真正根元素
}  // resolveXmlPath 结束

/**
 * @brief 按文件名缓存加载 XML 并解析 xpath（NED xmldoc()）。
 * 按文件缓存加载并解析 xpath
 */
cXMLElement *MinimalEnv::getXMLDocument(const char *filename, const char *xpath) {
    if ((!(filename)) || (!(filename[0]))) {  // 文件名为空
        throw cRuntimeError("getXMLDocument: empty filename");  // 路径为空无法打开
    }  // 文件名有效

    auto it = documentCache_.find(filename);  // 已解析过则复用树
    if (it == documentCache_.end()) {  // 缓存未命中
        cXMLElement *doc = parseDocument(filename);               // 首次：读盘
        it = documentCache_.emplace(filename, doc).first;         // 插入缓存
    }  // 缓存命中或已插入
    return resolveXmlPath(it->second, xpath);  // 按 xpath 取节点（不拷贝树）
}  // getXMLDocument 结束

/**
 * @brief 按内容缓存解析 XML 并解析 xpath（NED xml()）。
 * 按内容缓存解析并定位 xpath
 */
cXMLElement *MinimalEnv::getParsedXMLString(const char *content, const char *xpath) {
    if (!(content)) {  // 内容指针为空
        throw cRuntimeError("getParsedXMLString: null content");  // 空指针无法解析
    }  // 内容有效

    auto it = contentCache_.find(content);  // 同一字符串指针/内容作键
    if (it == contentCache_.end()) {  // 缓存未命中
        cXMLElement *doc = parseContent(content);                 // 首次：解析字符串
        it = contentCache_.emplace(content, doc).first;  // 插入缓存并取迭代器
    }  // 缓存命中或已插入
    return resolveXmlPath(it->second, xpath);  // 按 xpath 取节点
}  // getParsedXMLString 结束

/**
 * @brief 删除并移除指定文件名的缓存文档。
 * 从文件缓存中移除指定文档
 */
void MinimalEnv::forgetXMLDocument(const char *filename) {
    if (!(filename)) {  // 文件名为空
        return;  // 空名忽略
    }  // 文件名有效
    auto it = documentCache_.find(filename);  // 查找缓存项
    if (it != documentCache_.end()) {  // 找到缓存
        delete it->second;          // 释放 cXMLElement 树
        it->second = nullptr;       // 释放后置空
        documentCache_.erase(it);   // 从 map 拿掉
    }  // 未找到则无需操作
}  // forgetXMLDocument 结束

/**
 * @brief 删除并移除指定内容字符串的缓存文档。
 * 从内容缓存中移除指定文档
 */
void MinimalEnv::forgetParsedXMLString(const char *content) {
    if (!(content)) {  // 内容指针为空
        return;  // 空内容忽略
    }  // 内容有效
    auto it = contentCache_.find(content);  // 查找缓存项
    if (it != contentCache_.end()) {  // 找到缓存
        delete it->second;  // 释放 cXMLElement 树
        it->second = nullptr;  // 释放后置空
        contentCache_.erase(it);  // 从 map 拿掉
    }  // 未找到则无需操作
}  // forgetParsedXMLString 结束

/**
 * @brief 释放全部文件 XML 缓存。
 * 清空全部文件 XML 缓存
 */
void MinimalEnv::flushXMLDocumentCache(void) {
    for (auto &kv : documentCache_) {  // 遍历每个缓存项
        delete kv.second;  // 每棵树都 delete
        kv.second = nullptr;  // 释放后置空
    }  // 全部树已释放
    documentCache_.clear();  // 清空 map
}  // flushXMLDocumentCache 结束

/**
 * @brief 释放全部内容 XML 缓存。
 * 清空全部内容 XML 缓存
 */
void MinimalEnv::flushXMLParsedContentCache(void) {
    for (auto &kv : contentCache_) {  // 遍历每个缓存项
        delete kv.second;  // 每棵树都 delete
        kv.second = nullptr;  // 释放后置空
    }  // 全部树已释放
    contentCache_.clear();  // 清空 map
}  // flushXMLParsedContentCache 结束

}  // namespace adapter  // 结束 adapter 命名空间
}  // namespace simengine  // 结束 simengine 命名空间
