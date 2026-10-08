//=========================================================================
// 从 OMNeT++ 6.0.3 拷贝的默认 SAX 解析器声明。MinimalEnv 用来读 xml/xmldoc，勿改业务。
//=========================================================================
#ifndef __OMNETPP_COMMON_SAXPARSER_DEFAULT_H
#define __OMNETPP_COMMON_SAXPARSER_DEFAULT_H

#include <vector>
#include <string>
#include "saxparser.h"

namespace omnetpp {
namespace common {

class COMMON_API DefaultSaxParser : public SaxParser {
protected:
    bool containsDoctype(const char *s);

public:
    virtual void parseFile(const char *filename) override;
    virtual void parseContent(const char *content) override;
    virtual int getCurrentLineNumber() override { return -1; }
};

}  // namespace common
}  // namespace omnetpp

#endif
