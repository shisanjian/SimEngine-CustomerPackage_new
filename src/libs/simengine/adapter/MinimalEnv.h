#pragma once

#include <omnetpp.h>

#include <cstdio>
#include <map>
#include <string>

namespace simengine {
namespace adapter {

/**
 * @brief 空配置：不读 omnetpp.ini，模块参数一律使用 NED 默认值。
 */
class EmptyConfig : public omnetpp::cConfiguration {
protected:
    /** @brief 空键值对实现，所有查询均返回空。 */
    class NullKeyValue : public KeyValue {
    public:
        virtual ~NullKeyValue(void) {}
        /** @brief 返回空键名。 */
        virtual const char *getKey(void) const override { return nullptr; }
        /** @brief 返回空值。 */
        virtual const char *getValue(void) const override { return nullptr; }
        /** @brief 返回空基目录。 */
        virtual const char *getBaseDirectory(void) const override { return nullptr; }
    };
    NullKeyValue nullKeyValue; ///< 复用的空键值对象

    /** @brief 变量替换占位：原样返回输入字符串。 */
    virtual const char *substituteVariables(const char *value) const override { return value; }

public:
    virtual ~EmptyConfig(void) {}
    /** @brief 查询全局配置项，始终返回空。 */
    virtual const char *getConfigValue(const char *key) const override {
        (void)key;
        return nullptr;
    }

    /** @brief 查询全局配置条目，始终返回空键值。 */
    virtual const KeyValue &getConfigEntry(const char *key) const override {
        (void)key;
        return nullKeyValue;
    }

    /** @brief 查询按对象配置项，始终返回空。 */
    virtual const char *getPerObjectConfigValue(const char *objectFullPath,
                                        const char *keySuffix) const override {
        (void)objectFullPath;
        (void)keySuffix;
        return nullptr;
    }

    /** @brief 查询按对象配置条目，始终返回空键值。 */
    virtual const KeyValue &getPerObjectConfigEntry(const char *objectFullPath,
                                            const char *keySuffix) const override {
        (void)objectFullPath;
        (void)keySuffix;
        return nullKeyValue;
    }
};

/**
 * @brief 仿真运行环境（无 GUI / 可不依赖 omnetpp.ini）。
 *
 * 在 cNullEnvir 基础上补齐：
 *   - 参数读取（NED default）
 *   - 日志输出到 stdout
 *   - XML 参数解析（xml() / xmldoc()），与完整 Cmdenv 行为对齐，
 *     便于 Windows 开发与银河麒麟服务器部署使用同一套 NED。
 */
class MinimalEnv : public omnetpp::cNullEnvir {
public:
    /** @brief 构造最小运行环境并转发给 cNullEnvir。 */
    MinimalEnv(int argc, char **argv, omnetpp::cConfiguration *cfg);
    /** @brief 析构时清空 XML 文档与内容缓存。 */
    virtual ~MinimalEnv(void) override;

    /** @brief 读取模块参数：有默认值则接受，否则抛错。 */
    virtual void readParameter(omnetpp::cPar *par) override;

    /** @brief 将日志条目文本写入标准输出。 */
    virtual void log(omnetpp::cLogEntry *entry) override;

    /** @brief 暂停/停止时让 cRealTimeScheduler::waitUntil 尽快返回。 */
    virtual bool idle(void) override;

    /** @brief 按文件路径加载/缓存 XML（对应 NED xmldoc）。 */
    virtual omnetpp::cXMLElement *getXMLDocument(const char *filename,
                                         const char *xpath = nullptr) override;

    /** @brief 解析/缓存内联 XML 字符串（对应 NED xml）。 */
    virtual omnetpp::cXMLElement *getParsedXMLString(const char *content,
                                            const char *xpath = nullptr) override;

    /** @brief 从缓存中移除并释放指定文件 XML。 */
    virtual void forgetXMLDocument(const char *filename) override;
    /** @brief 从缓存中移除并释放指定内容 XML。 */
    virtual void forgetParsedXMLString(const char *content) override;
    /** @brief 清空并释放全部文件 XML 缓存。 */
    virtual void flushXMLDocumentCache(void) override;
    /** @brief 清空并释放全部内容 XML 缓存。 */
    virtual void flushXMLParsedContentCache(void) override;

private:
    using XmlDocMap = std::map<std::string, omnetpp::cXMLElement *>; ///< XML 缓存映射类型
    XmlDocMap documentCache_; ///< 按文件名缓存的 XML 文档树
    XmlDocMap contentCache_;  ///< 按内容字符串缓存的 XML 文档树

    /** @brief 从文件解析 XML 并返回文档树根。 */
    omnetpp::cXMLElement *parseDocument(const char *filename);
    /** @brief 从字符串解析 XML 并返回文档树根。 */
    omnetpp::cXMLElement *parseContent(const char *content);
    /** @brief 按 xpath 解析文档节点，空 xpath 则返回首个子节点。 */
    static omnetpp::cXMLElement *resolveXmlPath(omnetpp::cXMLElement *documentNode,
                                                const char *xpath);
};

}  // namespace adapter
}  // namespace simengine
