#pragma once

/**
 * @file ModuleRuntime.h
 * @brief 运行中按 NED 类型 create / delete 模块（仿真线程 takeNextEvent 前 flush）。
 */

#include "simapi/ISimulationControl.h"
#include "simapi/ModuleEvents.h"

#include <map>
#include <string>
#include <vector>

namespace omnetpp {
class cSimulation;
class cModule;
}

namespace simengine {
namespace adapter {

void fillModuleInfo(omnetpp::cModule *mod, ModuleInfo *out);

/** @brief parentPath 空=网络根。 */
omnetpp::cModule *findParentModule(omnetpp::cSimulation *sim, const std::string &parentPath);

void collectSubmodules(omnetpp::cModule *parent, bool recursive, std::vector<ModuleInfo> *out);

bool createNedModule(omnetpp::cSimulation *sim, const std::string &parentPath,
                     const std::string &nedType, const std::string &instanceName,
                     const std::map<std::string, std::string> &params, std::string *outPath,
                     std::string *err, simapi::ModuleOpError *errKind);

bool deleteNedModule(omnetpp::cSimulation *sim, const std::string &modulePath, std::string *err,
                     simapi::ModuleOpError *errKind);

}  // namespace adapter
}  // namespace simengine
