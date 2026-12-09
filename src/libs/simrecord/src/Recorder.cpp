/**
 * @file Recorder.cpp
 * @brief 有界队列加一条写线程。仿真线程和总线线程只负责把帧放进队列。
 *
 * 一场录制的生命周期：
 *   start  检查权限、建目录、打开文件、写 32 字节头、启动写线程
 *   note* / attach 的回调  编码后 enqueue，不直接写盘
 *   写线程 writerLoop  按入队顺序 writeFrame，追加到同一个 .srec
 *   stop   不再接收新帧，等队列写完，writeTrailer 写索引和文件尾
 *
 * 同一时间只录一个文件。pauseRecording 只丢掉暂停期间的新帧，文件保持打开。
 */

#include "simrecord/Recorder.h"

#include "Codec.h"
#include "RecordIo.h"
#include "simrecord/RunStore.h"
#include "simapi/BusEvents.h"
#include "simfw/EventBus.h"
#include "simfw/MiniJson.h"
#include "simauth/AuthService.h"
#include "simlogger/PerfStats.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

namespace simrecord {
namespace {

/** 队列里的一帧。编码已经完成，写线程只负责按这个顺序落盘。 */
struct Item {
    double simTime;                         // 帧上的仿真时刻。总线里没有仿真时刻的消息记 0
    uint64_t seq;                           // 入队序号，从 1 递增，用来保证回放顺序
    uint32_t flags;                         // bit0 = 命令。命令帧会写入文件，回放默认不重发
    std::string topic;                      // 主题名，例如 simrecord/maneuver
    std::vector<unsigned char> payload;     // codec::encode* 编好的载荷
};

/** 内存里的索引项。stop 时整表写到文件尾，回放靠 offset 跳到某一帧。 */
struct IndexEntry {
    double simTime;                         // 与帧头里的仿真时刻相同
    uint64_t seq;                           // 与帧头里的序号相同
    uint64_t offset;                        // 这一帧魔数在文件中的起始字节
    uint32_t flags;                         // 与帧头里的标志相同
};

/** 按字节原样写入。文件以二进制方式打开，这里不再做换行转换。 */
void writeBytes(std::ofstream *out, const void *data, std::size_t n) {
    out->write(static_cast<const char *>(data), static_cast<std::streamsize>(n));
}

/** 小端写出 4 字节无符号整数。低字节在前，与 RecordIo 的读取约定一致。 */
void writeU32(std::ofstream *out, uint32_t v) {
    unsigned char b[4];
    for (int i = 0; i < 4; ++i) {
        b[i] = static_cast<unsigned char>((v >> (8 * i)) & 0xffu);
    }
    writeBytes(out, b, 4);
}

/** 小端写出 8 字节无符号整数。序号和文件偏移都用它。 */
void writeU64(std::ofstream *out, uint64_t v) {
    unsigned char b[8];
    for (int i = 0; i < 8; ++i) {
        b[i] = static_cast<unsigned char>((v >> (8 * i)) & 0xffu);
    }
    writeBytes(out, b, 8);
}

/** 按本机小端内存布局写出 double。仿真时刻用它，不转成文本。 */
void writeF64(std::ofstream *out, double v) {
    unsigned char b[8];
    std::memcpy(b, &v, 8);
    writeBytes(out, b, 8);
}

/**
 * 为记录文件逐级创建父目录。
 * 反斜杠先换成斜杠，遇到每一层目录分隔符就 _mkdir 一次。
 * 盘符（如 "D:"）跳过。目录已存在时创建失败，调用方继续打开文件。
 */
void mkdirParent(const std::string &filePath) {
    std::string cur;
    for (std::size_t i = 0; i < filePath.size(); ++i) {
        cur.push_back(filePath[i] == '\\' ? '/' : filePath[i]);
        if (cur.back() != '/' || cur.size() <= 1) {
            continue;
        }
        std::string dir = cur.substr(0, cur.size() - 1);
#if defined(_WIN32)
        if (dir.size() == 2 && dir[1] == ':') {
            continue;
        }
        _mkdir(dir.c_str());
#else
        mkdir(dir.c_str(), 0755);
#endif
    }
}

/** 当前墙钟毫秒。只用于文件名和运行摘要，不写入仿真帧。 */
int64_t wallNowMs() {
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count());
}

/**
 * 把主题收成能放进文件名的一段。
 * 控制字符和 \ / : * ? " < > | 换成下划线，连续坏字符只留一个下划线。
 * 最长 48 字节，末尾的空格、点、下划线去掉。
 */
std::string sanitizeTopic(const std::string &topic) {
    std::string out;
    for (std::size_t i = 0; i < topic.size() && out.size() < 48; ++i) {
        const unsigned char c = static_cast<unsigned char>(topic[i]);
        const bool bad = c < 32 || c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
                         c == '"' || c == '<' || c == '>' || c == '|';
        if (bad) {
            if (!out.empty() && out[out.size() - 1] != '_') {
                out.push_back('_');
            }
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    while (!out.empty() && (out[out.size() - 1] == ' ' || out[out.size() - 1] == '.' ||
                            out[out.size() - 1] == '_')) {
        out.erase(out.size() - 1);
    }
    return out;
}

/** 用能否打开来判断路径是否已有文件。打不开就当成不存在，好让调用方使用这个名字。 */
bool fileExists(const std::string &path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    return static_cast<bool>(in);
}

}  // namespace

/**
 * 用本地墙钟和主题拼记录文件路径，本身不创建文件。
 * 形如 records/20260928_145012_123_主题.srec。
 * wallMs <= 0 时取调用这一刻。目录为空时用 "records"。
 * 同名已存在则追加 _2、_3，试到 _999 仍冲突则用 _overflow。
 */
std::string makeRecordFileName(const std::string &directory, const std::string &topic, int64_t wallMs) {
    if (wallMs <= 0) {
        wallMs = wallNowMs();                       // 用这次调用的墙钟，不使用仿真时刻
    }
    const std::time_t sec = static_cast<std::time_t>(wallMs / 1000);
    int ms = static_cast<int>(wallMs % 1000);
    if (ms < 0) {
        ms = -ms;
    }
    std::tm localTime;
    std::memset(&localTime, 0, sizeof(localTime));
#if defined(_WIN32)
    localtime_s(&localTime, &sec);
#else
    localtime_r(&sec, &localTime);
#endif
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d_%02d%02d%02d_%03d",
                  localTime.tm_year + 1900, localTime.tm_mon + 1, localTime.tm_mday,
                  localTime.tm_hour, localTime.tm_min, localTime.tm_sec, ms);
    const std::string slug = sanitizeTopic(topic);
    std::string dir = directory.empty() ? std::string("records") : directory;
    if (!dir.empty() && dir[dir.size() - 1] != '/' && dir[dir.size() - 1] != '\\') {
        dir.push_back('/');
    }
    const std::string body = slug.empty() ? std::string(stamp) : (std::string(stamp) + "_" + slug);
    std::string path = dir + body + ".srec";
    if (!fileExists(path)) {
        return path;
    }
    for (int n = 2; n < 1000; ++n) {                 // 同一毫秒里再次启动时换一个后缀
        path = dir + body + "_" + std::to_string(static_cast<long long>(n)) + ".srec";
        if (!fileExists(path)) {
            return path;
        }
    }
    return dir + body + "_overflow.srec";
}

/**
 * 录制器的内部状态。外层成员函数要直接读写字段，所以保持 public。
 * file、queue、index、writer 只在一场录制内有效。start 打开文件并拉起 writer，stop 等它写完尾再返回。
 */
class Recorder::Impl {
public:  // 外层 Recorder 的成员函数要读写这些字段，不能设成 private
    Impl()
        : recording(false),
          paused(false),
          stopping(false),
          hold(false),
          capacity(4096),
          nextSeq(1),
          accepted(0),
          dropped(0),
          bytesWritten(0),
          simTimeBits(0),
          bus(0) {}

    /** @brief 在已持有 mu 时按名字找主题。没有返回 -1。 */
    int findTopic(const std::string &topic) const {
        for (std::size_t i = 0; i < topics.size(); ++i) {
            if (topics[i].topic == topic) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /**
     * 写线程主循环。start 里启动，stop 把 stopping 置真并 join 它。
     * 持锁只为了取队列；writeFrame 在锁外写盘，避免仿真线程入队时被磁盘堵住。
     * 队列空且已经 stopping 时退出循环，然后写索引和文件尾。
     */
    void writerLoop() {
        while (true) {
            Item item;
            {
                std::unique_lock<std::mutex> lock(mu);
                if (hold.load() && !stopping.load()) {          // 测试按住写线程，队列才会满
                    cv.wait_for(lock, std::chrono::milliseconds(20));
                    continue;
                }
                if (queue.empty()) {
                    if (stopping.load()) {                      // 停止且没有残留，去写索引
                        break;
                    }
                    cv.wait_for(lock, std::chrono::milliseconds(50));
                    continue;
                }
                item = std::move(queue.front());
                queue.pop_front();
            }
            if (!writeFrame(item)) {
                std::lock_guard<std::mutex> lock(mu);
                lastError = "写记录帧失败";
                break;
            }
        }
        writeTrailer();                                         // 正常结束和写帧失败都会收尾并关文件
    }

    /**
     * 把一帧追加到已打开的 .srec。布局与 RecordIo.h 一致：
     *   FRM1、仿真时刻、序号、标志、主题长度和主题、载荷长度和载荷、CRC32。
     * CRC 从仿真时刻算到载荷，改掉时刻也会使这一帧失效。
     * 写成功后把起始偏移放进内存索引，供 stop 时一并写入文件尾。
     */
    bool writeFrame(const Item &item) {
        if (!file.is_open()) {
            return false;
        }
        const std::streampos pos = file.tellp();               // 这一帧的起始偏移，索引用它做跳转
        if (pos < 0) {
            return false;
        }
        std::vector<unsigned char> covered;                 // 从仿真时刻到载荷，不含魔数和 CRC 自身
        io::appendF64(&covered, item.simTime);
        io::appendU64(&covered, item.seq);
        io::appendU32(&covered, item.flags);
        io::appendU32(&covered, static_cast<uint32_t>(item.topic.size()));
        if (!item.topic.empty()) {
            covered.insert(covered.end(), item.topic.begin(), item.topic.end());
        }
        io::appendU32(&covered, static_cast<uint32_t>(item.payload.size()));
        if (!item.payload.empty()) {
            covered.insert(covered.end(), item.payload.begin(), item.payload.end());
        }
        const uint32_t crc = io::crc32(covered.data(), covered.size());
        writeU32(&file, io::kFrameMagic);                      // 小端落盘后是 ASCII "FRM1"
        writeBytes(&file, covered.data(), covered.size());
        writeU32(&file, crc);                                  // 时刻被改掉时，这个 CRC 对不上
        if (!file.good()) {
            return false;
        }
        IndexEntry entry;
        entry.simTime = item.simTime;
        entry.seq = item.seq;
        entry.offset = static_cast<uint64_t>(pos);
        entry.flags = item.flags;
        index.push_back(entry);
        const uint64_t wrote = static_cast<uint64_t>(file.tellp() - pos);
        bytesWritten.fetch_add(wrote);
        simlogger::PerfStats::noteRecordBytes(wrote);
        return true;
    }

    /**
     * 在全部帧之后写索引和 32 字节文件尾，然后 flush 并关闭文件。
     * 索引以 "SIMIDX01" 开头，每条是时刻、序号、偏移、标志，再加 4 字节保留字段凑成固定步长。
     * 文件尾 "SIMFTR01" 记下索引起点、索引字节数、条数和索引 CRC，回放打开时先读这里。
     */
    void writeTrailer() {
        if (!file.is_open()) {
            return;
        }
        const std::streampos indexPos = file.tellp();
        std::vector<unsigned char> indexBytes;
        indexBytes.insert(indexBytes.end(), io::kIndexMagic, io::kIndexMagic + 8);
        io::appendU32(&indexBytes, static_cast<uint32_t>(index.size()));
        for (std::size_t i = 0; i < index.size(); ++i) {
            io::appendF64(&indexBytes, index[i].simTime);
            io::appendU64(&indexBytes, index[i].seq);
            io::appendU64(&indexBytes, index[i].offset);
            io::appendU32(&indexBytes, index[i].flags);
            io::appendU32(&indexBytes, 0);                      // 保留，凑成固定步长
        }
        const uint32_t crc = io::crc32(indexBytes.data(), indexBytes.size());
        writeBytes(&file, indexBytes.data(), indexBytes.size());
        writeBytes(&file, io::kFooterMagic, 8);
        writeU64(&file, static_cast<uint64_t>(indexPos));
        writeU32(&file, static_cast<uint32_t>(indexBytes.size()));
        writeU32(&file, static_cast<uint32_t>(index.size()));
        writeU32(&file, crc);
        writeU32(&file, io::kFrameCrcHeader);                  // 1：帧 CRC 含仿真时刻。0 是旧文件
        file.flush();
        bytesWritten.store(static_cast<uint64_t>(file.tellp()));
        file.close();
    }

    /**
     * 仿真线程和总线线程共用的入队口。不写文件。
     * 没在录制、录制已暂停，或该主题没有打开记录时直接返回，不算丢帧。
     * 正在停止或队列达到 capacity 时丢弃并计数。
     * 入队成功后 notify_one，写线程被唤醒后按序号顺序落盘。
     */
    bool enqueue(double simTime, uint32_t flags, const std::string &topic,
                 std::vector<unsigned char> payload) {
        if (!recording.load()) {                                // 没在录制：模型每拍调用也几乎无成本
            return false;
        }
        if (paused.load()) {                                    // 录制暂停：仿真继续，这一拍不进文件
            return false;
        }
        std::lock_guard<std::mutex> lock(mu);
        // 名单里没有，或这项的 record 为 false：丢掉，不算队列满。运行中改名单后下一拍就按新名单判断。
        const int index = findTopic(topic);
        if (index < 0 || !topics[static_cast<std::size_t>(index)].record) {
            return false;
        }
        if (stopping.load() || queue.size() >= capacity) {
            dropped.fetch_add(1);
            simlogger::PerfStats::noteRecordDropped(1);
            return false;
        }
        Item item;
        item.simTime = simTime;
        item.seq = nextSeq++;
        item.flags = flags;
        item.topic = topic;
        item.payload = std::move(payload);
        queue.push_back(std::move(item));
        accepted.fetch_add(1);
        cv.notify_one();
        return true;
    }

    std::atomic<bool> recording;                                // start 末尾置真，stop 一开始置假，挡住新的 note*
    std::atomic<bool> paused;                                   // 只挡住新帧，写线程仍把已入队的帧写完
    std::atomic<bool> stopping;                                 // stop 置真后，写线程倒空队列就去写文件尾
    std::atomic<bool> hold;                                     // 为真时写线程不取队列，只给测试把队列撑满
    std::size_t capacity;                                       // 待写队列上限，start 时从 RecordOptions 抄入
    uint64_t nextSeq;                                           // 下一帧序号。只在持有 mu 时递增
    std::atomic<uint64_t> accepted;                             // 成功入队的帧数
    std::atomic<uint64_t> dropped;                              // 队列满或正在停止时丢掉的帧数
    std::atomic<uint64_t> bytesWritten;                         // 含文件头。stop 收尾后改成整个文件长度
    std::atomic<uint64_t> simTimeBits;                          // 仿真秒的内存位，避免 atomic<double>
    std::mutex mu;                                              // 保护 queue、path、lastError、nextSeq、topics
    std::condition_variable cv;                                 // 入队或 stop 时唤醒写线程
    std::deque<Item> queue;                                     // 待写帧，前端先写，保证与入队顺序一致
    std::ofstream file;                                         // start 打开，writeTrailer 关闭。只由写线程写帧
    std::vector<IndexEntry> index;                              // 每写完一帧追加一项，收尾时整表落盘
    std::thread writer;                                         // writerLoop。stop 里 join，返回时文件已关闭
    std::string lastError;                                      // 最近一次失败原因。成功的 start 会清掉
    std::string path;                                           // 当前或最近一次记录文件的完整路径
    simfw::EventBus *bus;                                       // attach 时记下，detach 时用来退订。0 表示没挂总线

    struct Watch {
        std::string topic;
        simfw::EventBus::Handle handle;
    };
    std::vector<Watch> watches;
    std::vector<TopicRecord> topics;                            // 要记录的主题。空表示全部不记
};

Recorder::Recorder() : impl_(new Impl()) {}

Recorder::~Recorder() {
    detach();                                                   // 先退订，避免总线回调打到已销毁的录制器
    stop();                                                     // 把残余帧和文件尾写完再释放 Impl
    delete impl_;
    impl_ = 0;
}

/** 进程内唯一实例。模型通过 note* 自由函数转到这里，宿主通过 start/stop 控制文件。 */
Recorder &Recorder::instance() {
    static Recorder recorder;
    return recorder;
}

/**
 * 开始一场录制。成功返回时文件头已在盘上，写线程已在等队列。
 * 模型此后调用 note* 才会入队。本函数不订阅总线。
 */
bool Recorder::start(const std::string &path, const RecordOptions &options) {
    // 认证关闭时 allowActive 直接通过。打开后，当前会话需要 Record 权限。
    if (!simauth::AuthService::instance().allowActive(simauth::Action::Record)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "没有录制权限";
        return false;
    }
    // 上一场还没 stop 时拒绝再开，避免两个写线程抢同一个文件流。
    if (impl_->recording.load()) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "已经在录制";
        return false;
    }
    mkdirParent(path);                                          // 父目录不存在就逐级创建
    // binary：按字节写，不把换行转成 CRLF。trunc：同名旧文件清空后重写。
    impl_->file.open(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!impl_->file) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "打不开记录文件";
        return false;
    }
    // 32 字节头：0..7 魔数 SIMREC01，8 起版本 1（小端），16 起头长度 32，其余为 0。
    unsigned char header[io::kHeaderBytes];
    std::memset(header, 0, sizeof(header));
    std::memcpy(header, io::kFileMagic, 8);
    header[8] = static_cast<unsigned char>(io::kVersion & 0xffu);  // version = 1，小端
    header[16] = static_cast<unsigned char>(io::kHeaderBytes);
    impl_->file.write(reinterpret_cast<char *>(header), io::kHeaderBytes);
    impl_->index.clear();                                       // 上一场的帧偏移不能带到这一场
    impl_->capacity = options.queueCapacity < 1 ? 1 : options.queueCapacity;
    impl_->nextSeq = 1;                                         // 这一场的第一帧序号是 1
    impl_->accepted.store(0);
    impl_->dropped.store(0);
    impl_->bytesWritten.store(io::kHeaderBytes);                // 头已经写下，先计入这 32 字节
    impl_->stopping.store(false);
    impl_->hold.store(options.holdWriter);                      // 生产路径保持 false，写线程马上可以取队列
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->path = path;
        impl_->queue.clear();
        impl_->lastError.clear();                               // 清掉上一次「没有权限」之类的失败原因
    }
    impl_->paused.store(false);
    impl_->recording.store(true);                               // 放到起线程之前，避免第一拍 note* 被丢掉
    impl_->writer = std::thread(&Impl::writerLoop, impl_);      // 之后由这条线程独占 file 的帧写入
    // 运行摘要是旁路记录：谁在什么场景录了哪个文件。写失败不影响 .srec 本身。
    if (!options.runStorePath.empty()) {
        FileRunStore runs(options.runStorePath);
        RunRecord run;
        run.wallMs = wallNowMs();
        run.operatorName = options.operatorName;
        run.scenario = options.scenario;
        run.topic = options.topic;
        run.recordFile = path;
        runs.append(run);                                       // 运行摘要失败不取消录制
    }
    return true;
}

/**
 * 结束这场录制。先拒绝新帧，再唤醒写线程把队列和文件尾写完，join 后才返回。
 * 没在录制且写线程已结束时直接成功。权限不在这里检查，避免停不下来。
 */
bool Recorder::stop() {
    if (!impl_->recording.load() && !impl_->writer.joinable()) {
        return true;
    }
    impl_->recording.store(false);                              // 先挡住新的 note
    impl_->stopping.store(true);
    impl_->hold.store(false);                                   // 松开测试按住，让剩余帧落盘
    impl_->cv.notify_all();
    if (impl_->writer.joinable()) {
        impl_->writer.join();
    }
    return impl_->lastError.empty();
}

bool Recorder::recording() const { return impl_->recording.load(); }

/** 暂停追加。文件和写线程保持不动，暂停期间的 note* 直接返回，不计入丢帧。 */
bool Recorder::pauseRecording() {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::Record)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "没有录制权限";
        return false;
    }
    if (!impl_->recording.load()) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "还没有在录制";
        return false;
    }
    impl_->paused.store(true);                                 // 仿真线程照常 note*，这里直接丢掉
    return true;
}

/** 取消暂停，后续 note* 继续追加到 start 打开的同一个文件。 */
bool Recorder::resumeRecording() {
    if (!simauth::AuthService::instance().allowActive(simauth::Action::Record)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "没有录制权限";
        return false;
    }
    if (!impl_->recording.load()) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = "还没有在录制";
        return false;
    }
    impl_->paused.store(false);                                // 继续往同一个文件追加
    return true;
}

bool Recorder::recordingPaused() const { return impl_->paused.load(); }

/** 按住或放开写线程。hold 为真时写线程空转不取队列，只用于把队列撑满做丢帧测试。 */
void Recorder::setWriterHold(bool hold) {
    impl_->hold.store(hold);
    impl_->cv.notify_all();
}

/**
 * 订阅宿主总线上会录制的主题。回调在总线线程里编码并 enqueue，不在这里写文件。
 * 重复 attach 会先 detach，避免同一条消息进队两次。
 */
void Recorder::attach(simfw::EventBus &bus) {
    detach();                                                   // 先卸掉上一轮订阅，避免重复记录
    impl_->bus = &bus;
    // 每条订阅都在总线线程上编码，然后入队。命令主题打上 kFlagCommand，回放默认不重发。
    impl_->watches.push_back(Impl::Watch{
        simapi::StateEvent::topic(),
        bus.subscribe<simapi::StateEvent>([this](const simapi::StateEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeState(event, &payload);
            impl_->enqueue(simTimeSec(), 0, simapi::StateEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::HeartbeatEvent::topic(),
        bus.subscribe<simapi::HeartbeatEvent>([this](const simapi::HeartbeatEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeHeartbeat(event, &payload);
            impl_->enqueue(event.simTimeSec, 0, simapi::HeartbeatEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::HostQuitEvent::topic(),
        bus.subscribe<simapi::HostQuitEvent>([this](const simapi::HostQuitEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeHostQuit(event, &payload);
            impl_->enqueue(simTimeSec(), io::kFlagCommand, simapi::HostQuitEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::ClockModeEvent::topic(),
        bus.subscribe<simapi::ClockModeEvent>([this](const simapi::ClockModeEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeClockMode(event, &payload);
            impl_->enqueue(simTimeSec(), io::kFlagCommand, simapi::ClockModeEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::CreateModuleEvent::topic(),
        bus.subscribe<simapi::CreateModuleEvent>([this](const simapi::CreateModuleEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeCreateModule(event, &payload);
            impl_->enqueue(simTimeSec(), io::kFlagCommand, simapi::CreateModuleEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::DeleteModuleEvent::topic(),
        bus.subscribe<simapi::DeleteModuleEvent>([this](const simapi::DeleteModuleEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeDeleteModule(event, &payload);
            impl_->enqueue(simTimeSec(), io::kFlagCommand, simapi::DeleteModuleEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::ModuleOpResultEvent::topic(),
        bus.subscribe<simapi::ModuleOpResultEvent>([this](const simapi::ModuleOpResultEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeModuleOp(event, &payload);
            impl_->enqueue(simTimeSec(), 0, simapi::ModuleOpResultEvent::topic(), std::move(payload));
        })});
    impl_->watches.push_back(Impl::Watch{
        simapi::EchoAckEvent::topic(),
        bus.subscribe<simapi::EchoAckEvent>([this](const simapi::EchoAckEvent &event) {
            std::vector<unsigned char> payload;
            codec::encodeEchoAck(event, &payload);
            impl_->enqueue(event.timestamp, 0, simapi::EchoAckEvent::topic(), std::move(payload));
        })});
}

/** 按 attach 时记下的句柄退订。没挂过总线时只清空列表。销毁 EventBus 之前必须调用。 */
void Recorder::detach() {
    if (!impl_->bus) {
        impl_->watches.clear();
        return;
    }
    for (std::size_t i = 0; i < impl_->watches.size(); ++i) {
        impl_->bus->unsubscribe(impl_->watches[i].topic, impl_->watches[i].handle);
    }
    impl_->watches.clear();
    impl_->bus = 0;
}

/** 编码一拍机动后入队。主题 simrecord/maneuver，标志 0，回放时会重发。 */
void Recorder::noteManeuver(const ManeuverFact &fact) {
    std::vector<unsigned char> payload;
    codec::encodeManeuver(fact, &payload);
    impl_->enqueue(fact.simTimeSec, 0, ManeuverFact::topic(), std::move(payload));
}

/** 编码一次探测后入队。主题 simrecord/detection。 */
void Recorder::noteDetection(const DetectionFact &fact) {
    std::vector<unsigned char> payload;
    codec::encodeDetection(fact, &payload);
    impl_->enqueue(fact.simTimeSec, 0, DetectionFact::topic(), std::move(payload));
}

/** 编码一次发射成功后入队。主题 simrecord/launch。失败的发射不会走到这里。 */
void Recorder::noteLaunch(const LaunchFact &fact) {
    std::vector<unsigned char> payload;
    codec::encodeLaunch(fact, &payload);
    impl_->enqueue(fact.simTimeSec, 0, LaunchFact::topic(), std::move(payload));
}

/** 编码一次命中后入队。主题 simrecord/hit。 */
void Recorder::noteHit(const HitFact &fact) {
    std::vector<unsigned char> payload;
    codec::encodeHit(fact, &payload);
    impl_->enqueue(fact.simTimeSec, 0, HitFact::topic(), std::move(payload));
}

/** 编码退出命令后入队。打上命令标志，文件里有这一帧，回放默认跳过。 */
void Recorder::noteHostQuit(const std::string &reason, double simTimeSec) {
    simapi::HostQuitEvent event(reason);
    std::vector<unsigned char> payload;
    codec::encodeHostQuit(event, &payload);
    impl_->enqueue(simTimeSec, io::kFlagCommand, simapi::HostQuitEvent::topic(), std::move(payload));
}

void Recorder::setSimTimeSec(double simTimeSec) {
    uint64_t bits = 0;
    std::memcpy(&bits, &simTimeSec, sizeof(bits));
    impl_->simTimeBits.store(bits);
}

double Recorder::simTimeSec() const {
    const uint64_t bits = impl_->simTimeBits.load();
    double simTimeSec = 0.0;
    std::memcpy(&simTimeSec, &bits, sizeof(simTimeSec));
    return simTimeSec;
}

namespace {

/** @brief 读配置文件里的 topics，不改录制器状态。失败时写 error。 */
bool readTopicConfig(const std::string &path, std::vector<TopicRecord> *out, std::string *error) {
    simfw::json::Value root;
    std::string parseError;
    if (!simfw::json::loadFile(path, &root, &parseError)) {
        if (error) {
            *error = parseError;
        }
        return false;
    }
    const simfw::json::Value *topics = root.find("topics");
    if (!topics || !topics->isArr()) {
        if (error) {
            *error = "记录配置缺少 topics 数组";
        }
        return false;
    }
    std::vector<TopicRecord> rules;
    for (std::size_t i = 0; i < topics->arr.size(); ++i) {
        const simfw::json::Value &item = topics->arr[i];
        TopicRecord rule;
        if (item.isStr()) {
            rule.topic = item.str;
            rule.record = true;
        } else if (item.isObj()) {
            const simfw::json::Value *name = item.find("name");
            if (!name || !name->isStr() || name->str.empty()) {
                if (error) {
                    *error = "记录配置里有主题名为空";
                }
                return false;
            }
            rule.topic = name->str;
            const simfw::json::Value *record = item.find("record");
            if (!record) {
                rule.record = true;
            } else if (!record->isBool()) {
                if (error) {
                    *error = "记录配置 record 必须是 true 或 false";
                }
                return false;
            } else {
                rule.record = record->b;
            }
        } else {
            if (error) {
                *error = "记录配置 topics 里只能是字符串或对象";
            }
            return false;
        }
        if (rule.topic.empty()) {
            if (error) {
                *error = "记录配置里有主题名为空";
            }
            return false;
        }
        bool replaced = false;
        for (std::size_t j = 0; j < rules.size(); ++j) {
            if (rules[j].topic == rule.topic) {
                rules[j].record = rule.record;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            rules.push_back(rule);
        }
    }
    if (out) {
        *out = rules;
    }
    if (error) {
        error->clear();
    }
    return true;
}

}  // namespace

bool Recorder::loadTopicConfig(const std::string &path) {
    std::vector<TopicRecord> rules;
    std::string error;
    if (!readTopicConfig(path, &rules, &error)) {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->lastError = error.empty() ? std::string("记录配置读取失败") : error;
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->topics.swap(rules);
    impl_->lastError.clear();
    return true;
}

bool Recorder::addTopic(const std::string &topic) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (topic.empty()) {
        impl_->lastError = "主题名为空";
        return false;
    }
    if (impl_->findTopic(topic) >= 0) {
        impl_->lastError = "主题已存在";
        return false;
    }
    TopicRecord rule;
    rule.topic = topic;
    rule.record = true;
    impl_->topics.push_back(rule);
    impl_->lastError.clear();
    return true;
}

int Recorder::addTopics(const std::vector<std::string> &topics) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    int added = 0;
    std::string error;
    for (std::size_t i = 0; i < topics.size(); ++i) {
        if (topics[i].empty()) {
            error = "主题名为空";
            continue;
        }
        if (impl_->findTopic(topics[i]) >= 0) {
            error = "主题已存在";
            continue;
        }
        TopicRecord rule;
        rule.topic = topics[i];
        rule.record = true;
        impl_->topics.push_back(rule);
        ++added;
    }
    if (added > 0 || topics.empty()) {
        impl_->lastError.clear();
    } else {
        impl_->lastError = error.empty() ? std::string("没有新主题") : error;
    }
    return added;
}

bool Recorder::removeTopic(const std::string &topic) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int index = impl_->findTopic(topic);
    if (index < 0) {
        impl_->lastError = "主题不存在";
        return false;
    }
    impl_->topics.erase(impl_->topics.begin() + index);
    impl_->lastError.clear();
    return true;
}

int Recorder::removeTopics(const std::vector<std::string> &topics) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    int removed = 0;
    for (std::size_t i = 0; i < topics.size(); ++i) {
        const int index = impl_->findTopic(topics[i]);
        if (index < 0) {
            continue;
        }
        impl_->topics.erase(impl_->topics.begin() + index);
        ++removed;
    }
    impl_->lastError.clear();
    return removed;
}

bool Recorder::updateTopic(const std::string &topic, bool record) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int index = impl_->findTopic(topic);
    if (index < 0) {
        impl_->lastError = "主题不存在";
        return false;
    }
    impl_->topics[static_cast<std::size_t>(index)].record = record;
    impl_->lastError.clear();
    return true;
}

int Recorder::updateTopics(const std::vector<TopicRecord> &topics) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    int updated = 0;
    for (std::size_t i = 0; i < topics.size(); ++i) {
        const int index = impl_->findTopic(topics[i].topic);
        if (index < 0) {
            continue;
        }
        impl_->topics[static_cast<std::size_t>(index)].record = topics[i].record;
        ++updated;
    }
    impl_->lastError.clear();
    return updated;
}

bool Recorder::queryTopic(const std::string &topic, bool *record) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    const int index = impl_->findTopic(topic);
    if (index < 0) {
        if (record) {
            *record = false;
        }
        return false;
    }
    if (record) {
        *record = impl_->topics[static_cast<std::size_t>(index)].record;
    }
    return true;
}

std::vector<TopicRecord> Recorder::queryTopics() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->topics;
}

std::vector<TopicRecord> Recorder::queryTopics(const std::vector<std::string> &topics) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<TopicRecord> out;
    for (std::size_t i = 0; i < topics.size(); ++i) {
        const int index = impl_->findTopic(topics[i]);
        if (index >= 0) {
            out.push_back(impl_->topics[static_cast<std::size_t>(index)]);
        }
    }
    return out;
}

bool Recorder::topicEnabled(const std::string &topic) const {
    bool record = false;
    return queryTopic(topic, &record) && record;
}

uint64_t Recorder::accepted() const { return impl_->accepted.load(); }
uint64_t Recorder::dropped() const { return impl_->dropped.load(); }
uint64_t Recorder::bytesWritten() const { return impl_->bytesWritten.load(); }

std::string Recorder::path() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->path;
}

std::string Recorder::lastError() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->lastError;
}

}  // namespace simrecord
