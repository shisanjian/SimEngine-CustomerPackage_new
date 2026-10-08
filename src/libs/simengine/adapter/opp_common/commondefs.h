//=========================================================================
// 从 OMNeT++ 6.0.3 拷贝的 common 导出宏。opp_common SAX 用，勿当仿真业务改。
//=========================================================================
#ifndef __OMNETPP_COMMON_COMMONDEFS_H
#define __OMNETPP_COMMON_COMMONDEFS_H

#include "omnetpp/platdep/platdefs.h"

namespace omnetpp {
namespace common {

#if defined(COMMON_EXPORT)
#  define COMMON_API OPP_DLLEXPORT
#elif defined(COMMON_IMPORT) || defined(OMNETPPLIBS_IMPORT)
#  define COMMON_API OPP_DLLIMPORT
#else
#  define COMMON_API
#endif

}  // namespace common
}  // namespace omnetpp

#endif
