//=========================================================================
// 从 OMNeT++ 6.0.3 src/common/saxparser.h 拷贝的 SAX 接口（仅 API）。
// 供 MinimalEnv 解析 NED 的 xml() / xmldoc()，不要当业务代码改。
//=========================================================================
#ifndef __OMNETPP_COMMON_SAXPARSER_H
#define __OMNETPP_COMMON_SAXPARSER_H

#include <cstdio>
#include "commondefs.h"

namespace omnetpp {
namespace common {

class SaxParser;

class COMMON_API SaxHandler {
protected:
    SaxParser *parser = nullptr;

public:
    virtual ~SaxHandler() {}
    virtual void setParser(SaxParser *p) { this->parser = p; }
    virtual void startElement(const char *name, const char **atts) = 0;
    virtual void endElement(const char *name) = 0;
    virtual void characterData(const char *s, int len) = 0;
    virtual void processingInstruction(const char *target, const char *data) = 0;
};

class COMMON_API SaxParser {
protected:
    SaxHandler *saxHandler = nullptr;

public:
    SaxParser() {}
    virtual ~SaxParser() {}
    virtual void setHandler(SaxHandler *sh) {
        saxHandler = sh;
        saxHandler->setParser(this);
    }
    virtual void parseFile(const char *filename) = 0;
    virtual void parseContent(const char *content) = 0;
    virtual int getCurrentLineNumber() = 0;
};

}  // namespace common
}  // namespace omnetpp

#endif
