/**
 * @file EngineInjectMessage.cc
 * @brief 插件注入报文：字段拷贝与数字解析。
 */

#include "EngineInjectMessage.h"

#include <cstdlib>
#include <sstream>

namespace models {

EngineInjectMessage::EngineInjectMessage(const char *name) : omnetpp::cMessage(name) {}

EngineInjectMessage::EngineInjectMessage(const EngineInjectMessage &other)
    : omnetpp::cMessage(other) {
    copyFrom(other);
}

EngineInjectMessage &EngineInjectMessage::operator=(const EngineInjectMessage &other) {
    if (this == &other) {
        return *this;
    }
    omnetpp::cMessage::operator=(other);
    copyFrom(other);
    return *this;
}

void EngineInjectMessage::copyFrom(const EngineInjectMessage &other) {
    fields_ = other.fields_;
    typeId_ = other.typeId_;
    payload_ = other.payload_;
}

bool EngineInjectMessage::hasField(const std::string &key) const {
    return fields_.find(key) != fields_.end();
}

std::string EngineInjectMessage::field(const std::string &key) const {
    const auto it = fields_.find(key);
    return it == fields_.end() ? std::string() : it->second;
}

bool EngineInjectMessage::fieldAsDouble(const std::string &key, double *out) const {
    if ((!(out)) || (!(hasField(key)))) {
        return false;
    }
    const std::string &s = fields_.find(key)->second;
    if (s.empty()) {
        return false;
    }
    std::istringstream is(s);
    double v = 0.0;
    is >> v;
    if (!(is)) {
        return false;
    }
    *out = v;
    return true;
}

}  // namespace models
