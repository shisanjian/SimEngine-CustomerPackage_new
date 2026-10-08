#pragma once

/**
 * @file Codec.h
 * @brief 把已知事件编成字节，再从字节解回来。录制和回放共用同一套函数。
 */

#include "simrecord/Facts.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simfw {
class EventBus;
}

namespace simapi {
struct StateEvent;
struct HeartbeatEvent;
struct HostQuitEvent;
struct ClockModeEvent;
struct CreateModuleEvent;
struct DeleteModuleEvent;
struct ModuleOpResultEvent;
struct EchoAckEvent;
}

namespace simrecord {
namespace codec {

bool encodeManeuver(const ManeuverFact &fact, std::vector<unsigned char> *out);
bool encodeDetection(const DetectionFact &fact, std::vector<unsigned char> *out);
bool encodeLaunch(const LaunchFact &fact, std::vector<unsigned char> *out);
bool encodeHit(const HitFact &fact, std::vector<unsigned char> *out);

bool decodeManeuverBytes(const unsigned char *data, std::size_t size, ManeuverFact *out);
bool decodeDetectionBytes(const unsigned char *data, std::size_t size, DetectionFact *out);
bool decodeLaunchBytes(const unsigned char *data, std::size_t size, LaunchFact *out);
bool decodeHitBytes(const unsigned char *data, std::size_t size, HitFact *out);
bool encodeState(const simapi::StateEvent &event, std::vector<unsigned char> *out);
bool encodeHeartbeat(const simapi::HeartbeatEvent &event, std::vector<unsigned char> *out);
bool encodeHostQuit(const simapi::HostQuitEvent &event, std::vector<unsigned char> *out);
bool encodeClockMode(const simapi::ClockModeEvent &event, std::vector<unsigned char> *out);
bool encodeCreateModule(const simapi::CreateModuleEvent &event, std::vector<unsigned char> *out);
bool encodeDeleteModule(const simapi::DeleteModuleEvent &event, std::vector<unsigned char> *out);
bool encodeModuleOp(const simapi::ModuleOpResultEvent &event, std::vector<unsigned char> *out);
bool encodeEchoAck(const simapi::EchoAckEvent &event, std::vector<unsigned char> *out);

/** @brief 主题是否属于“重发会改引擎”的命令。 */
bool isCommandTopic(const std::string &topic);

/**
 * @brief 按主题解码并 publish。主题不认识或字节不够时返回 false。
 * 调用方负责跳过命令帧。
 */
bool publishPayload(simfw::EventBus &bus, const std::string &topic,
                    const unsigned char *data, std::size_t size);

}  // namespace codec
}  // namespace simrecord
