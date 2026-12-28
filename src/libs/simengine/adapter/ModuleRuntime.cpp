/**
 * @file ModuleRuntime.cpp
 * @brief 动态创建/删除 NED 模块：find 类型 → create → 写参 → buildInside → initialize。
 */

#include "adapter/ModuleRuntime.h"

#include <omnetpp.h>

#include <sstream>

using namespace omnetpp;

namespace simengine {
namespace adapter {
namespace {

int g_dynSeq = 0;

cModuleType *findNedType(const std::string &nedType) {
    if (nedType.empty()) {
        return nullptr;
    }
    cModuleType *type = cModuleType::find(nedType.c_str());
    if (type) {
        return type;
    }
    if (nedType.find('.') == std::string::npos) {
        const char *prefixes[8] = {
            "simengine.tests.",     "simengine.platform.", "simengine.weapons.",
            "simengine.sensors.",   "simengine.comm.",     "simengine.scenarios.",
            "simengine.samples.",
        };
        for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i) {
            type = cModuleType::find((std::string(prefixes[i]) + nedType).c_str());
            if (type) {
                return type;
            }
        }
    }
    const std::string::size_type dot = nedType.rfind('.');
    if ((dot != std::string::npos) && (dot + 1 < nedType.size())) {
        type = cModuleType::find(nedType.substr(dot + 1).c_str());
    }
    return type;
}

std::string uniqueChildName(cModule *parent, const std::string &wanted) {
    if ((!(wanted.empty())) && (!(parent->getSubmodule(wanted.c_str())))) {
        return wanted;
    }
    while (1) {
        ++g_dynSeq;
        std::ostringstream os;
        os << (wanted.empty() ? "dyn" : wanted.c_str()) << "_" << g_dynSeq;
        const std::string n = os.str();
        if (!(parent->getSubmodule(n.c_str()))) {
            return n;
        }
    }
}

}  // namespace

void fillModuleInfo(cModule *mod, ModuleInfo *out) {
    if ((!(mod)) || (!(out))) {
        return;
    }
    out->path = mod->getFullPath();
    out->name = mod->getName() ? mod->getName() : "";
    out->nedType = mod->getNedTypeName() ? mod->getNedTypeName() : "";
    cModule *parent = mod->getParentModule();
    out->parentPath = parent ? parent->getFullPath() : std::string();
    out->id = mod->getId();
    out->isSimple = mod->isSimple();
}

cModule *findParentModule(cSimulation *sim, const std::string &parentPath) {
    if (!(sim)) {
        return nullptr;
    }
    if (parentPath.empty()) {
        return sim->getSystemModule();
    }
    return sim->findModuleByPath(parentPath.c_str());
}

void collectSubmodules(cModule *parent, bool recursive, std::vector<ModuleInfo> *out) {
    if ((!(parent)) || (!(out))) {
        return;
    }
    for (cModule::SubmoduleIterator it(parent); !(it.end()); ++it) {
        cModule *ch = *it;
        if (!(ch)) {
            continue;
        }
        ModuleInfo info;
        fillModuleInfo(ch, &info);
        out->push_back(info);
        if (recursive) {
            collectSubmodules(ch, true, out);
        }
    }
}

bool createNedModule(cSimulation *sim, const std::string &parentPath, const std::string &nedType,
                     const std::string &instanceName, const std::map<std::string, std::string> &params,
                     std::string *outPath, std::string *err, simapi::ModuleOpError *errKind) {
    if (!(sim)) {
        if (err) {
            *err = "simulation not ready";
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::SimulationNotReady;
        }
        return false;
    }
    cModule *parent = findParentModule(sim, parentPath);
    if (!(parent)) {
        if (err) {
            *err = "parent module not found: " + parentPath;
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::ParentNotFound;
        }
        return false;
    }
    cModuleType *type = findNedType(nedType);
    if (!(type)) {
        if (err) {
            *err = "NED type not found: " + nedType;
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::NedTypeNotFound;
        }
        return false;
    }
    const std::string name = uniqueChildName(parent, instanceName);
    cModule *mod = nullptr;
    try {
        mod = type->create(name.c_str(), parent);
        for (std::map<std::string, std::string>::const_iterator it = params.begin();
             it != params.end(); ++it) {
            if (mod->hasPar(it->first.c_str())) {
                cPar &p = mod->par(it->first.c_str());
                if (p.getType() == cPar::STRING) {
                    p = it->second;
                } else {
                    p.parse(it->second.c_str());
                }
            }
        }
        mod->finalizeParameters();
        mod->buildInside();
        mod->scheduleStart(sim->getSimTime());
        mod->callInitialize();
        if (outPath) {
            *outPath = mod->getFullPath();
        }
        return true;
    } catch (const std::exception &ex) {
        if (mod != nullptr) {
            try {
                mod->deleteModule();
            } catch (...) {
            }
        }
        if (err) {
            *err = ex.what();
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::EngineException;
        }
        return false;
    }
}

bool deleteNedModule(cSimulation *sim, const std::string &modulePath, std::string *err,
                     simapi::ModuleOpError *errKind) {
    if (!(sim)) {
        if (err) {
            *err = "simulation not ready";
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::SimulationNotReady;
        }
        return false;
    }
    cModule *mod = sim->findModuleByPath(modulePath.c_str());
    if (!(mod)) {
        if (err) {
            *err = "module not found: " + modulePath;
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::ModuleNotFound;
        }
        return false;
    }
    if (mod == sim->getSystemModule()) {
        if (err) {
            *err = "cannot delete network root";
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::DeleteNetworkRoot;
        }
        return false;
    }
    try {
        mod->deleteModule();
        return true;
    } catch (const std::exception &ex) {
        if (err) {
            *err = ex.what();
        }
        if (errKind) {
            *errKind = simapi::ModuleOpError::EngineException;
        }
        return false;
    }
}

}  // namespace adapter
}  // namespace simengine
