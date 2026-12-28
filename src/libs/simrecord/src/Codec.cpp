/**
 * @file Codec.cpp
 * @brief 已知主题的二进制编码。字段顺序就是文件格式，回放按同一顺序解码。
 */

#include "Codec.h"

#include "RecordIo.h"
#include "simapi/BusEvents.h"
#include "simfw/EventBus.h"

#include <map>
#include <vector>

namespace simrecord {
namespace codec {
namespace {

using simrecord::io::Cursor;
using simrecord::io::appendF64;
using simrecord::io::appendStr;
using simrecord::io::appendU32;
using simrecord::io::appendU8;
using simrecord::io::appendU64;

bool encodeTarget(const simapi::EchoTarget &target, std::vector<unsigned char> *out) {
    appendU32(out, static_cast<uint32_t>(target.id));  // 目标 ID 按无符号位型保存
    appendStr(out, target.name);
    appendF64(out, target.pos.x);
    appendF64(out, target.pos.y);
    appendF64(out, target.pos.z);
    appendU8(out, target.active ? 1 : 0);
    return true;
}

bool decodeTarget(Cursor *cur, simapi::EchoTarget *target) {
    int32_t id = 0;
    if (!(cur->i32(&id))) {
        return false;
    }
    target->id = id;
    if (!(cur->str(&target->name))) {
        return false;
    }
    if ((!(cur->f64(&target->pos.x))) || (!(cur->f64(&target->pos.y))) || (!(cur->f64(&target->pos.z)))) {
        return false;
    }
    unsigned char active = 0;
    if (!(cur->u8(&active))) {
        return false;
    }
    target->active = active != 0;
    return true;
}

bool decodeManeuver(Cursor *cur, ManeuverFact *fact) {
    return (cur->f64(&fact->simTimeSec)) && (cur->str(&fact->platformId)) && (cur->str(&fact->kind)) && 
           (cur->str(&fact->side)) && (cur->f64(&fact->latitude)) && (cur->f64(&fact->longitude)) && 
           (cur->f64(&fact->altitudeM)) && (cur->f64(&fact->headingDeg)) && (cur->f64(&fact->speedMps)) && 
           cur->i32(&fact->alive);
}

bool decodeDetection(Cursor *cur, DetectionFact *fact) {
    return (cur->f64(&fact->simTimeSec)) && (cur->str(&fact->radarPlatformId)) && 
           (cur->str(&fact->targetId)) && (cur->f64(&fact->distanceKm)) && (cur->f64(&fact->latitude)) && 
           cur->f64(&fact->longitude);
}

bool decodeLaunch(Cursor *cur, LaunchFact *fact) {
    return (cur->f64(&fact->simTimeSec)) && (cur->str(&fact->shooterId)) && (cur->str(&fact->missileId)) && 
           (cur->str(&fact->targetId)) && (cur->f64(&fact->latitude)) && (cur->f64(&fact->longitude)) && 
           cur->f64(&fact->headingDeg);
}

bool decodeHit(Cursor *cur, HitFact *fact) {
    return (cur->f64(&fact->simTimeSec)) && (cur->str(&fact->missileId)) && (cur->str(&fact->targetId)) && 
           (cur->str(&fact->shooterId)) && (cur->f64(&fact->distanceKm)) && (cur->f64(&fact->latitude)) && 
           cur->f64(&fact->longitude);
}

}  // namespace

bool decodeManeuverBytes(const unsigned char *data, std::size_t size, ManeuverFact *out) {
    if (!(out)) {
        return false;
    }
    io::Cursor cur(data, size);
    return decodeManeuver(&cur, out);
}

bool decodeDetectionBytes(const unsigned char *data, std::size_t size, DetectionFact *out) {
    if (!(out)) {
        return false;
    }
    io::Cursor cur(data, size);
    return decodeDetection(&cur, out);
}

bool decodeLaunchBytes(const unsigned char *data, std::size_t size, LaunchFact *out) {
    if (!(out)) {
        return false;
    }
    io::Cursor cur(data, size);
    return decodeLaunch(&cur, out);
}

bool decodeHitBytes(const unsigned char *data, std::size_t size, HitFact *out) {
    if (!(out)) {
        return false;
    }
    io::Cursor cur(data, size);
    return decodeHit(&cur, out);
}

bool encodeManeuver(const ManeuverFact &fact, std::vector<unsigned char> *out) {
    out->clear();
    appendF64(out, fact.simTimeSec);
    appendStr(out, fact.platformId);
    appendStr(out, fact.kind);
    appendStr(out, fact.side);
    appendF64(out, fact.latitude);
    appendF64(out, fact.longitude);
    appendF64(out, fact.altitudeM);
    appendF64(out, fact.headingDeg);
    appendF64(out, fact.speedMps);
    appendU32(out, static_cast<uint32_t>(fact.alive));
    return true;
}

bool encodeDetection(const DetectionFact &fact, std::vector<unsigned char> *out) {
    out->clear();
    appendF64(out, fact.simTimeSec);
    appendStr(out, fact.radarPlatformId);
    appendStr(out, fact.targetId);
    appendF64(out, fact.distanceKm);
    appendF64(out, fact.latitude);
    appendF64(out, fact.longitude);
    return true;
}

bool encodeLaunch(const LaunchFact &fact, std::vector<unsigned char> *out) {
    out->clear();
    appendF64(out, fact.simTimeSec);
    appendStr(out, fact.shooterId);
    appendStr(out, fact.missileId);
    appendStr(out, fact.targetId);
    appendF64(out, fact.latitude);
    appendF64(out, fact.longitude);
    appendF64(out, fact.headingDeg);
    return true;
}

bool encodeHit(const HitFact &fact, std::vector<unsigned char> *out) {
    out->clear();
    appendF64(out, fact.simTimeSec);
    appendStr(out, fact.missileId);
    appendStr(out, fact.targetId);
    appendStr(out, fact.shooterId);
    appendF64(out, fact.distanceKm);
    appendF64(out, fact.latitude);
    appendF64(out, fact.longitude);
    return true;
}

bool encodeState(const simapi::StateEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendU32(out, static_cast<uint32_t>(event.state));
    appendU8(out, static_cast<unsigned char>(event.message));
    return true;
}

bool encodeHeartbeat(const simapi::HeartbeatEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendF64(out, event.simTimeSec);
    appendU64(out, event.tick);
    return true;
}

bool encodeHostQuit(const simapi::HostQuitEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendStr(out, event.reason);
    return true;
}

bool encodeClockMode(const simapi::ClockModeEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendU32(out, static_cast<uint32_t>(event.mode));
    appendF64(out, event.scale);
    return true;
}

bool encodeCreateModule(const simapi::CreateModuleEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendStr(out, event.parentPath);
    appendStr(out, event.nedType);
    appendStr(out, event.instanceName);
    appendU32(out, static_cast<uint32_t>(event.params.size()));
    for (std::map<std::string, std::string>::const_iterator it = event.params.begin();
         it != event.params.end(); ++it) {
        appendStr(out, it->first);
        appendStr(out, it->second);
    }
    return true;
}

bool encodeDeleteModule(const simapi::DeleteModuleEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendStr(out, event.modulePath);
    return true;
}

bool encodeModuleOp(const simapi::ModuleOpResultEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendU8(out, event.ok ? 1 : 0);
    appendU8(out, static_cast<unsigned char>(event.op));
    appendU8(out, static_cast<unsigned char>(event.error));
    appendStr(out, event.modulePath);
    appendStr(out, event.detail);
    return true;
}

bool encodeEchoAck(const simapi::EchoAckEvent &event, std::vector<unsigned char> *out) {
    out->clear();
    appendU8(out, event.ok ? 1 : 0);
    appendU32(out, static_cast<uint32_t>(event.code));
    appendU64(out, static_cast<uint64_t>(event.seq));
    unsigned char score[4];
    (void)std::memcpy(score, &event.score, 4);
    out->insert(out->end(), score, score + 4);
    appendF64(out, event.timestamp);
    appendU32(out, static_cast<uint32_t>(event.severity));
    appendStr(out, event.text);
    encodeTarget(event.primary, out);
    appendU32(out, static_cast<uint32_t>(event.tags.size()));
    for (std::size_t i = 0; i < event.tags.size(); ++i) {
        appendU32(out, static_cast<uint32_t>(event.tags[i]));
    }
    appendU32(out, static_cast<uint32_t>(event.targets.size()));
    for (std::size_t i = 0; i < event.targets.size(); ++i) {
        encodeTarget(event.targets[i], out);
    }
    appendU32(out, static_cast<uint32_t>(event.metrics.size()));
    for (std::map<std::string, double>::const_iterator it = event.metrics.begin();
         it != event.metrics.end(); ++it) {
        appendStr(out, it->first);
        appendF64(out, it->second);
    }
    appendF64(out, event.origin[0]);
    appendF64(out, event.origin[1]);
    appendF64(out, event.origin[2]);
    return true;
}

bool isCommandTopic(const std::string &topic) {
    return (topic == simapi::HostQuitEvent::topic()) || (topic == simapi::ClockModeEvent::topic()) || 
           (topic == simapi::CreateModuleEvent::topic()) || (topic == simapi::DeleteModuleEvent::topic());
}

bool publishPayload(simfw::EventBus &bus, const std::string &topic, const unsigned char *data,
                    std::size_t size) {
    Cursor cur(data, size);
    if (topic == ManeuverFact::topic()) {
        ManeuverFact fact;
        if (!(decodeManeuver(&cur, &fact))) {
            return false;
        }
        bus.publish(fact);
        return true;
    }
    if (topic == DetectionFact::topic()) {
        DetectionFact fact;
        if (!(decodeDetection(&cur, &fact))) {
            return false;
        }
        bus.publish(fact);
        return true;
    }
    if (topic == LaunchFact::topic()) {
        LaunchFact fact;
        if (!(decodeLaunch(&cur, &fact))) {
            return false;
        }
        bus.publish(fact);
        return true;
    }
    if (topic == HitFact::topic()) {
        HitFact fact;
        if (!(decodeHit(&cur, &fact))) {
            return false;
        }
        bus.publish(fact);
        return true;
    }
    if (topic == simapi::StateEvent::topic()) {
        simapi::StateEvent event;
        uint32_t state = 0;
        unsigned char reason = 0;
        if ((!(cur.u32(&state))) || (!(cur.u8(&reason)))) {
            return false;
        }
        event.state = static_cast<simengine::SimulationState>(state);
        event.message = static_cast<simengine::StateReason>(reason);
        bus.publish(event);
        return true;
    }
    if (topic == simapi::HeartbeatEvent::topic()) {
        simapi::HeartbeatEvent event;
        if ((!(cur.f64(&event.simTimeSec))) || (!(cur.u64(&event.tick)))) {
            return false;
        }
        bus.publish(event);
        return true;
    }
    if (topic == simapi::HostQuitEvent::topic()) {
        simapi::HostQuitEvent event;
        if (!(cur.str(&event.reason))) {
            return false;
        }
        bus.publish(event);
        return true;
    }
    if (topic == simapi::ClockModeEvent::topic()) {
        simapi::ClockModeEvent event;
        uint32_t mode = 0;
        if ((!(cur.u32(&mode))) || (!(cur.f64(&event.scale)))) {
            return false;
        }
        event.mode = static_cast<simengine::ClockMode>(mode);
        bus.publish(event);
        return true;
    }
    if (topic == simapi::CreateModuleEvent::topic()) {
        simapi::CreateModuleEvent event;
        uint32_t count = 0;
        if ((!(cur.str(&event.parentPath))) || (!(cur.str(&event.nedType))) || (!(cur.str(&event.instanceName))) || (!(cur.u32(&count)))) {
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            std::string key;
            std::string value;
            if ((!(cur.str(&key))) || (!(cur.str(&value)))) {
                return false;
            }
            event.params[key] = value;
        }
        bus.publish(event);
        return true;
    }
    if (topic == simapi::DeleteModuleEvent::topic()) {
        simapi::DeleteModuleEvent event;
        if (!(cur.str(&event.modulePath))) {
            return false;
        }
        bus.publish(event);
        return true;
    }
    if (topic == simapi::ModuleOpResultEvent::topic()) {
        simapi::ModuleOpResultEvent event;
        unsigned char ok = 0;
        unsigned char op = 0;
        unsigned char errKind = 0;
        if ((!(cur.u8(&ok))) || (!(cur.u8(&op))) || (!(cur.u8(&errKind))) || (!(cur.str(&event.modulePath))) || (!(cur.str(&event.detail)))) {
            return false;
        }
        event.ok = ok != 0;
        event.op = static_cast<simapi::ModuleOp>(op);
        event.error = static_cast<simapi::ModuleOpError>(errKind);
        bus.publish(event);
        return true;
    }
    if (topic == simapi::EchoAckEvent::topic()) {
        simapi::EchoAckEvent event;
        unsigned char ok = 0;
        uint64_t seq = 0;
        uint32_t severity = 0;
        uint32_t tagCount = 0;
        uint32_t targetCount = 0;
        uint32_t metricCount = 0;
        if ((!(cur.u8(&ok))) || (!(cur.i32(&event.code))) || (!(cur.u64(&seq))) || (!(cur.f32(&event.score))) || (!(cur.f64(&event.timestamp))) || (!(cur.u32(&severity))) || (!(cur.str(&event.text)))) {
            return false;
        }
        event.ok = ok != 0;
        event.seq = static_cast<int64_t>(seq);
        event.severity = static_cast<simapi::EchoSeverity>(severity);
        if ((!(decodeTarget(&cur, &event.primary))) || (!(cur.u32(&tagCount)))) {
            return false;
        }
        for (uint32_t i = 0; i < tagCount; ++i) {
            int32_t tag = 0;
            if (!(cur.i32(&tag))) {
                return false;
            }
            event.tags.push_back(tag);
        }
        if (!(cur.u32(&targetCount))) {
            return false;
        }
        for (uint32_t i = 0; i < targetCount; ++i) {
            simapi::EchoTarget target;
            if (!(decodeTarget(&cur, &target))) {
                return false;
            }
            event.targets.push_back(target);
        }
        if (!(cur.u32(&metricCount))) {
            return false;
        }
        for (uint32_t i = 0; i < metricCount; ++i) {
            std::string key;
            double value = 0.0;
            if ((!(cur.str(&key))) || (!(cur.f64(&value)))) {
                return false;
            }
            event.metrics[key] = value;
        }
        if ((!(cur.f64(&event.origin[0]))) || (!(cur.f64(&event.origin[1]))) || (!(cur.f64(&event.origin[2])))) {
            return false;
        }
        bus.publish(event);
        return true;
    }
    return false;
}

}  // namespace codec
}  // namespace simrecord
