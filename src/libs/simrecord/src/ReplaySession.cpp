/**
 * @file ReplaySession.cpp
 * @brief 读记录文件，按仿真时刻重发到 EventBus。命令帧默认跳过。
 */

#include "simrecord/ReplaySession.h"

#include "Codec.h"
#include "RecordIo.h"
#include "simrecord/RecordQuery.h"
#include "simauth/AuthService.h"
#include "simfw/EventBus.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace simrecord {
namespace {

struct IndexEntry {
    double simTime;     // 该帧仿真时刻
    uint64_t seq;       // 入队序号，同一时刻用它保持先后
    uint64_t offset;    // 帧在文件中的位置
    uint32_t flags;     // bit0 = 命令
};

struct Frame {
    double simTime;
    uint64_t seq;
    uint32_t flags;
    std::string topic;
    std::vector<unsigned char> payload;
};

/** @brief topics 为空表示不过滤。否则帧主题必须在名单里。 */
bool topicSelected(const std::string &frameTopic, const std::vector<std::string> &topics) {
    if (topics.empty()) {
        return true;
    }
    for (std::size_t i = 0; i < topics.size(); ++i) {
        if (topics[i] == frameTopic) {
            return true;
        }
    }
    return false;
}

/** @brief 把一帧写成查询字节里的一条。布局与 decodeSerializedFrames 对应。 */
void appendSerializedFrame(std::vector<unsigned char> *out, const StoredFrame &frame) {
    io::appendF64(out, frame.simTimeSec);
    io::appendU64(out, frame.seq);
    io::appendU32(out, frame.flags);
    io::appendStr(out, frame.topic);
    io::appendU32(out, static_cast<uint32_t>(frame.payload.size()));
    if (!frame.payload.empty()) {
        out->insert(out->end(), frame.payload.begin(), frame.payload.end());
    }
}

/** @brief 从内存文件里按小端读一个 u32。调用方保证剩下的字节够。 */
uint32_t readU32(const unsigned char *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t readU64(const unsigned char *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(p[i]) << (8 * i);
    }
    return v;
}

/**
 * @brief 解析一帧。校验失败返回 false，不把半截载荷交出去。
 * coverHeader 为真时，CRC 从仿真时刻算到载荷。为假时只核对载荷，用来读旧文件。
 */
bool readFrame(const std::vector<unsigned char> &file, uint64_t offset, Frame *frame, bool coverHeader) {
    if (offset + 4 + 8 + 8 + 4 + 4 > file.size()) {  // 魔数、时刻、序号、标志、主题长度至少要有
        return false;
    }
    const unsigned char *p = file.data() + static_cast<std::size_t>(offset);
    if (readU32(p) != io::kFrameMagic) {
        return false;
    }
    p += 4;
    std::memcpy(&frame->simTime, p, 8);
    p += 8;
    frame->seq = readU64(p);
    p += 8;
    frame->flags = readU32(p);
    p += 4;
    const uint32_t topicLen = readU32(p);
    p += 4;
    const std::size_t used = static_cast<std::size_t>(p - (file.data() + static_cast<std::size_t>(offset)));
    if (topicLen > 1024u * 1024u || used + topicLen + 4 > file.size() - static_cast<std::size_t>(offset) &&
                                         used + topicLen + 4 > file.size()) {
        return false;
    }
    if (static_cast<std::size_t>(offset) + used + topicLen + 4 > file.size()) {
        return false;
    }
    frame->topic.assign(reinterpret_cast<const char *>(p), topicLen);
    p += topicLen;
    const uint32_t payloadLen = readU32(p);
    p += 4;
    if (payloadLen > 8u * 1024u * 1024u) {
        return false;
    }
    if (static_cast<std::size_t>(p - file.data()) + payloadLen + 4 > file.size()) {
        return false;
    }
    frame->payload.assign(p, p + payloadLen);
    const unsigned char *crcAt = p + payloadLen;
    const uint32_t stored = readU32(crcAt);
    uint32_t actual = 0;
    if (coverHeader) {
        const unsigned char *start = file.data() + static_cast<std::size_t>(offset) + 4;  // 跳过魔数
        actual = io::crc32(start, static_cast<std::size_t>(crcAt - start));
    } else {
        actual = io::crc32(frame->payload.empty() ? 0 : frame->payload.data(), frame->payload.size());
    }
    return stored == actual;                         // 时刻或载荷被改过就整帧作废
}

}  // namespace

class ReplaySession::Impl {
public:  // 外层回放类要读写这些字段
    Impl()
        : bus(0),
          scale(0.0),
          allowCommands(false),
          playing(false),
          pauseFlag(false),
          stopFlag(false),
          cursor(0),
          published(0),
          skipped(0),
          frameCoversHeader(false) {}

    /** @brief 暂停时停在这里。停止会把暂停标志清掉，然后从这里返回。 */
    bool waitIfPaused() {
        while (pauseFlag.load() && !stopFlag.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return !stopFlag.load();
    }

    /**
     * @brief 两帧之间分段睡。暂停后不再把这段睡完，下一帧先不发。
     * 继续之后接着睡剩下的时间，再发这一帧，不跳过也不重发。
     */
    bool waitFrameGap(double waitSec) {
        int left = static_cast<int>(waitSec * 1000.0);
        if (left < 1) {
            left = 1;
        }
        while (left > 0) {
            if (!waitIfPaused()) {
                return false;
            }
            const int slice = left < 20 ? left : 20;
            std::this_thread::sleep_for(std::chrono::milliseconds(slice));
            left -= slice;
        }
        return waitIfPaused();
    }

    void loop() {
        double previous = -1.0;                     // 上一帧仿真时刻，用来算要睡多久
        for (std::size_t i = cursor; i < index.size(); ++i) {
            if (stopFlag.load()) {
                break;
            }
            if (!waitIfPaused()) {
                break;
            }
            Frame frame;
            if (!readFrame(file, index[i].offset, &frame, frameCoversHeader)) {
                std::lock_guard<std::mutex> lock(mu);
                lastError = "记录帧校验失败";
                break;
            }
            double scaleNow = 0.0;
            {
                std::lock_guard<std::mutex> lock(mu);
                scaleNow = scale;
            }
            if (scaleNow > 0.0 && previous >= 0.0) {
                const double delta = frame.simTime - previous;  // 两帧之间的仿真秒
                if (delta > 0.0) {
                    double waitSec = delta / scaleNow;
                    if (waitSec > 60.0) {            // 单次等待封顶，避免坏时刻把线程睡死
                        waitSec = 60.0;
                    }
                    if (!waitFrameGap(waitSec)) {    // 暂停时停住，不把下一帧发出去
                        break;
                    }
                }
            }
            previous = frame.simTime;
            if ((frame.flags & io::kFlagCommand) != 0 && !allowCommands.load()) {
                skipped.fetch_add(1);               // 留在文件里，但不重发去改引擎
                continue;
            }
            if (!bus || !codec::publishPayload(*bus, frame.topic, frame.payload.data(), frame.payload.size())) {
                std::lock_guard<std::mutex> lock(mu);
                lastError = "无法重发主题 " + frame.topic;
                break;
            }
            published.fetch_add(1);
        }
        playing.store(false);
    }

    std::vector<unsigned char> file;                // 整份记录。一场回放的体量远小于内存
    std::vector<IndexEntry> index;
    simfw::EventBus *bus;
    double scale;
    std::atomic<bool> allowCommands;
    std::atomic<bool> playing;
    std::atomic<bool> pauseFlag;
    std::atomic<bool> stopFlag;
    std::size_t cursor;                             // seek 之后从哪一条索引开始
    std::atomic<int> published;
    std::atomic<int> skipped;
    bool frameCoversHeader;                         // 真：帧 CRC 含仿真时刻。假：只含载荷
    std::mutex mu;
    std::string lastError;
    std::thread worker;
};

ReplaySession::ReplaySession() : impl_(new Impl()) {}

ReplaySession::~ReplaySession() {
    stop();
    delete impl_;
    impl_ = 0;
}

bool ReplaySession::open(const std::string &path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!in) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "打不开记录文件";
        return false;
    }
    in.seekg(0, std::ios::end);
    const std::streamoff length = in.tellg();
    if (length < static_cast<std::streamoff>(io::kHeaderBytes + io::kFooterBytes)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "记录文件太短";
        return false;
    }
    if (length > static_cast<std::streamoff>(512ull * 1024ull * 1024ull)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "记录文件超过 512MB";
        return false;
    }
    in.seekg(0, std::ios::beg);
    impl_->file.resize(static_cast<std::size_t>(length));
    in.read(reinterpret_cast<char *>(impl_->file.data()), length);
    if (!in) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "读记录文件失败";
        return false;
    }
    if (std::memcmp(impl_->file.data(), io::kFileMagic, 8) != 0) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "不是记录文件";
        return false;
    }
    const uint32_t version = readU32(impl_->file.data() + 8);
    if (version != io::kVersion) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "记录文件版本不支持";
        return false;
    }
    const unsigned char *footer = impl_->file.data() + impl_->file.size() - io::kFooterBytes;
    if (std::memcmp(footer, io::kFooterMagic, 8) != 0) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "记录文件尾损坏";
        return false;
    }
    const uint64_t indexOffset = readU64(footer + 8);
    const uint32_t indexBytes = readU32(footer + 16);
    const uint32_t storedCrc = readU32(footer + 24);
    const uint32_t frameScheme = readU32(footer + 28);
    if (frameScheme != io::kFrameCrcPayload && frameScheme != io::kFrameCrcHeader) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "记录文件版本不支持";
        return false;
    }
    impl_->frameCoversHeader = frameScheme == io::kFrameCrcHeader;
    if (indexOffset + indexBytes > impl_->file.size()) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "索引超出文件";
        return false;
    }
    const unsigned char *indexPtr = impl_->file.data() + static_cast<std::size_t>(indexOffset);
    if (io::crc32(indexPtr, indexBytes) != storedCrc) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "索引校验失败";
        return false;
    }
    if (indexBytes < 12 || std::memcmp(indexPtr, io::kIndexMagic, 8) != 0) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "索引头不对";
        return false;
    }
    const uint32_t count = readU32(indexPtr + 8);
    const std::size_t entryBytes = 8 + 8 + 8 + 4 + 4;  // 时刻、序号、偏移、标志、保留
    if (12ull + static_cast<uint64_t>(count) * entryBytes != indexBytes) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "索引长度和条数不一致";
        return false;
    }
    impl_->index.clear();
    impl_->index.reserve(count);
    const unsigned char *entry = indexPtr + 12;
    for (uint32_t i = 0; i < count; ++i) {
        IndexEntry item;
        std::memcpy(&item.simTime, entry, 8);
        item.seq = readU64(entry + 8);
        item.offset = readU64(entry + 16);
        item.flags = readU32(entry + 24);
        Frame frame;
        if (!readFrame(impl_->file, item.offset, &frame, impl_->frameCoversHeader)) {
            std::lock_guard<std::mutex> lock(impl_->mu);
            impl_->lastError = "记录帧校验失败";
            impl_->index.clear();
            return false;
        }
        impl_->index.push_back(item);
        entry += entryBytes;
    }
    std::sort(impl_->index.begin(), impl_->index.end(), [](const IndexEntry &a, const IndexEntry &b) {
        if (a.simTime < b.simTime) {
            return true;
        }
        if (b.simTime < a.simTime) {
            return false;
        }
        return a.seq < b.seq;                            // 同一仿真时刻保持记录顺序
    });
    impl_->cursor = 0;
    impl_->published.store(0);
    impl_->skipped.store(0);
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError.clear();
    }
    return true;
}

void ReplaySession::bind(simfw::EventBus &bus) { impl_->bus = &bus; }

void ReplaySession::setScale(double scale) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->scale = scale;
}

void ReplaySession::setAllowCommands(bool allow) { impl_->allowCommands.store(allow); }

bool ReplaySession::seek(double simTimeSec) {
    if (impl_->playing.load()) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "播放中不能跳转";
        return false;
    }
    impl_->cursor = impl_->index.size();                 // 默认跳到结尾：后面没有更晚的帧
    for (std::size_t i = 0; i < impl_->index.size(); ++i) {
        if (impl_->index[i].simTime + 1e-9 >= simTimeSec) {
            impl_->cursor = i;
            break;
        }
    }
    return true;
}

bool ReplaySession::play() {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::ReplayQuery)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "没有回放权限";
        return false;
    }
    if (!impl_->bus) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "还没有绑定 EventBus";
        return false;
    }
    if (impl_->file.empty()) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "还没有打开记录文件";
        return false;
    }
    if (impl_->playing.load()) {
        return false;
    }
    impl_->stopFlag.store(false);
    impl_->pauseFlag.store(false);
    impl_->published.store(0);
    impl_->skipped.store(0);
    impl_->playing.store(true);
    try {
        impl_->worker = std::thread(&Impl::loop, impl_);
    } catch (...) {
        impl_->playing.store(false);
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "回放线程没有启动";
        return false;
    }
    return true;
}

void ReplaySession::pause() { impl_->pauseFlag.store(true); }

void ReplaySession::resume() { impl_->pauseFlag.store(false); }

void ReplaySession::stop() {
    impl_->stopFlag.store(true);
    impl_->pauseFlag.store(false);
    if (impl_->worker.joinable()) {
        impl_->worker.join();                           // 等到回放线程自己退出
    }
}

void ReplaySession::wait() {
    if (impl_->worker.joinable()) {                     // 只等这场放完，不提前置停止标志
        impl_->worker.join();
    }
}

bool ReplaySession::playing() const { return impl_->playing.load(); }

int ReplaySession::published() const { return impl_->published.load(); }

int ReplaySession::skippedCommands() const { return impl_->skipped.load(); }

std::string ReplaySession::lastError() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->lastError;
}

bool ReplaySession::collectStored(const std::string &topic, double tBeginSec, double tEndSec,
                                  std::vector<StoredFrame> *out) const {
    std::vector<std::string> topics;
    if (!topic.empty()) {
        topics.push_back(topic);
    }
    return collectStored(topics, tBeginSec, tEndSec, TimeOrder::Ascending, out);
}

bool ReplaySession::collectStored(const std::vector<std::string> &topics, double tBeginSec, double tEndSec,
                                  TimeOrder order, std::vector<StoredFrame> *out) const {
    if (!out) {
        return false;
    }
    out->clear();
    if (impl_->file.empty()) {                              // 还没 open，或打开失败
        return false;
    }
    for (std::size_t i = 0; i < impl_->index.size(); ++i) {
        if (impl_->index[i].simTime + 1e-9 < tBeginSec) {
            continue;                                       // 早于查询起点
        }
        if (tEndSec >= 0.0 && impl_->index[i].simTime > tEndSec + 1e-9) {
            continue;                                       // tEndSec < 0 表示不设上限
        }
        Frame frame;
        if (!readFrame(impl_->file, impl_->index[i].offset, &frame, impl_->frameCoversHeader)) {
            return false;                                   // 载荷 CRC 不对，不把半截帧交出去
        }
        if (!topicSelected(frame.topic, topics)) {
            continue;
        }
        StoredFrame stored;
        stored.simTimeSec = frame.simTime;
        stored.seq = frame.seq;
        stored.flags = frame.flags;
        stored.topic = frame.topic;
        stored.payload.swap(frame.payload);
        out->push_back(std::move(stored));
    }
    if (order == TimeOrder::Descending) {
        std::reverse(out->begin(), out->end());            // 索引已按时刻升序，反转后就是倒序
    }
    return true;
}

bool ReplaySession::collectSerialized(const std::string &topic, double tBeginSec, double tEndSec,
                                      TimeOrder order, std::vector<unsigned char> *out) const {
    std::vector<std::string> topics;
    if (!topic.empty()) {
        topics.push_back(topic);
    }
    return collectSerialized(topics, tBeginSec, tEndSec, order, out);
}

bool ReplaySession::collectSerialized(const std::vector<std::string> &topics, double tBeginSec,
                                      double tEndSec, TimeOrder order,
                                      std::vector<unsigned char> *out) const {
    if (!out) {
        return false;
    }
    std::vector<StoredFrame> frames;
    if (!collectStored(topics, tBeginSec, tEndSec, order, &frames)) {
        return false;
    }
    out->clear();
    io::appendU32(out, static_cast<uint32_t>(frames.size()));
    for (std::size_t i = 0; i < frames.size(); ++i) {
        appendSerializedFrame(out, frames[i]);
    }
    return true;
}

bool queryEngineFile(const std::string &path, const std::string &topic, double tBeginSec, double tEndSec,
                     std::vector<StoredFrame> *out, std::string *error) {
    ReplaySession session;                                  // 只用来校验并读索引，不启动回放线程
    if (!session.open(path)) {
        if (error) {
            *error = session.lastError();
        }
        return false;
    }
    if (!session.collectStored(topic, tBeginSec, tEndSec, out)) {
        if (error) {
            *error = session.lastError().empty() ? std::string("查询记录失败") : session.lastError();
        }
        return false;
    }
    if (error) {
        error->clear();
    }
    return true;
}

bool decodeStoredManeuver(const StoredFrame &frame, ManeuverFact *out) {
    // 主题不对就不要按机动去解，避免把探测载荷误读成位置
    return frame.topic == ManeuverFact::topic() &&
           codec::decodeManeuverBytes(frame.payload.data(), frame.payload.size(), out);
}

bool decodeStoredDetection(const StoredFrame &frame, DetectionFact *out) {
    return frame.topic == DetectionFact::topic() &&
           codec::decodeDetectionBytes(frame.payload.data(), frame.payload.size(), out);
}

bool decodeStoredLaunch(const StoredFrame &frame, LaunchFact *out) {
    return frame.topic == LaunchFact::topic() &&
           codec::decodeLaunchBytes(frame.payload.data(), frame.payload.size(), out);
}

bool decodeStoredHit(const StoredFrame &frame, HitFact *out) {
    return frame.topic == HitFact::topic() &&
           codec::decodeHitBytes(frame.payload.data(), frame.payload.size(), out);
}

namespace {

bool openAndQuery(const std::string &path, const std::vector<std::string> &topics, double tBeginSec,
                  double tEndSec, TimeOrder order, std::vector<StoredFrame> *frames,
                  std::vector<unsigned char> *bytes, std::string *error) {
    ReplaySession session;
    if (!session.open(path)) {
        if (error) {
            *error = session.lastError();
        }
        return false;
    }
    const bool ok = frames ? session.collectStored(topics, tBeginSec, tEndSec, order, frames)
                           : session.collectSerialized(topics, tBeginSec, tEndSec, order, bytes);
    if (!ok) {
        if (error) {
            *error = session.lastError().empty() ? std::string("查询记录失败") : session.lastError();
        }
        return false;
    }
    if (error) {
        error->clear();
    }
    return true;
}

std::vector<std::string> oneTopic(const std::string &topic) {
    std::vector<std::string> topics;
    if (!topic.empty()) {
        topics.push_back(topic);
    }
    return topics;
}

}  // namespace

bool queryBySimTime(const std::string &path, const std::string &topic, double tBeginSec, double tEndSec,
                    TimeOrder order, std::vector<StoredFrame> *out, std::string *error) {
    return openAndQuery(path, oneTopic(topic), tBeginSec, tEndSec, order, out, 0, error);
}

bool queryBySimTime(const std::string &path, const std::vector<std::string> &topics, double tBeginSec,
                    double tEndSec, TimeOrder order, std::vector<StoredFrame> *out, std::string *error) {
    return openAndQuery(path, topics, tBeginSec, tEndSec, order, out, 0, error);
}

bool querySerializedBySimTime(const std::string &path, const std::string &topic, double tBeginSec,
                              double tEndSec, TimeOrder order, std::vector<unsigned char> *out,
                              std::string *error) {
    return openAndQuery(path, oneTopic(topic), tBeginSec, tEndSec, order, 0, out, error);
}

bool querySerializedBySimTime(const std::string &path, const std::vector<std::string> &topics,
                              double tBeginSec, double tEndSec, TimeOrder order,
                              std::vector<unsigned char> *out, std::string *error) {
    return openAndQuery(path, topics, tBeginSec, tEndSec, order, 0, out, error);
}

bool decodeSerializedFrames(const std::vector<unsigned char> &bytes, std::vector<StoredFrame> *out) {
    if (!out) {
        return false;
    }
    out->clear();
    io::Cursor cur(bytes.empty() ? 0 : bytes.data(), bytes.size());
    uint32_t count = 0;
    if (!cur.u32(&count)) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        StoredFrame frame;
        uint32_t flags = 0;
        std::string payload;
        if (!cur.f64(&frame.simTimeSec) || !cur.u64(&frame.seq) || !cur.u32(&flags) || !cur.str(&frame.topic) ||
            !cur.str(&payload)) {
            out->clear();
            return false;
        }
        frame.flags = flags;
        frame.payload.assign(payload.begin(), payload.end());
        out->push_back(std::move(frame));
    }
    if (cur.remaining() != 0) {
        out->clear();
        return false;
    }
    return true;
}

}  // namespace simrecord
