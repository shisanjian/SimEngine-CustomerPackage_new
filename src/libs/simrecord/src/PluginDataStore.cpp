/**
 * @file PluginDataStore.cpp
 * @brief 插件记录写成 .plg。魔数、目录、清单都和仿真引擎的 .srec 分开。
 *
 * 文件布局（小端）：
 *   32 字节头 "SIMPLG01" + version=1
 *   若干条记录：魔数 PLG1、仿真秒、墙钟毫秒、插件 ID、类型名、载荷、载荷 CRC
 *   索引 "PLGIDX01" + 条数
 *   32 字节尾 "PLGFTR01"：索引偏移、索引长度、条数、索引 CRC
 *
 * 打开期间查询走内存，避免去读还没写完文件尾的文件。
 * close 才把索引和文件尾补上，之后 queryPluginFile 从磁盘读。
 */

#include "simrecord/PluginDataStore.h"

#include "RecordIo.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>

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

const char kFileMagic[8] = {'S', 'I', 'M', 'P', 'L', 'G', '0', '1'};
const char kIndexMagic[8] = {'P', 'L', 'G', 'I', 'D', 'X', '0', '1'};
const char kFooterMagic[8] = {'P', 'L', 'G', 'F', 'T', 'R', '0', '1'};
const char kCatalogHeader[22] = "# simplugin-catalog 1";
const uint32_t kRecordMagic = 0x31474C50U;  // 小端是 "PLG1"
const uint32_t kVersion = 1U;
const std::size_t kHeaderBytes = 32;
const std::size_t kFooterBytes = 32;

/** 插件记录用的墙钟毫秒。和仿真秒分开，只用于文件名和清单。 */
int64_t wallNowMs(void) {
    return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count());
}

/** 插件 ID 会进目录名。去掉 Windows 路径里不允许的字符，避免写出目录外面。 */
std::string sanitizeId(const std::string &text) {
    std::string out;
    for (std::size_t i = 0; (i < text.size()) && (out.size() < 48); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const bool bad = (c < 32) || (c == '\\') || (c == '/') || (c == ':') || (c == '*') || (c == '?') || 
                         (c == '"') || (c == '<') || (c == '>') || (c == '|');
        if (bad) {
            if ((!(out.empty())) && (out[out.size() - 1] != '_')) {
                out.push_back('_');
            }
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    if (out.empty()) {
        out = "plugin";
    }
    return out;
}

void mkdirOne(const std::string &dir) {
    if (dir.empty()) {
        return;
    }
#if defined(_WIN32)
    _mkdir(dir.c_str());
#else
    mkdir(dir.c_str(), 0755);  /* octal */
#endif
}

void mkdirParent(const std::string &filePath) {
    std::string cur;
    for (std::size_t i = 0; i < filePath.size(); ++i) {
        const char c = filePath[i];
        cur.push_back(c);
        if ((c != '/') && (c != '\\')) {
            continue;
        }
        if ((cur.size() == 3) && (cur[1] == ':')) {             // "C:/"
            continue;
        }
        mkdirOne(cur);
    }
}

uint32_t readU32(const unsigned char *p) {
    return (static_cast<uint32_t>(p[0])) | ((static_cast<uint32_t>(p[1])) << (8)) |
           ((static_cast<uint32_t>(p[2])) << (16)) | ((static_cast<uint32_t>(p[3])) << (24));
}

uint64_t readU64(const unsigned char *p) {
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= ((static_cast<uint64_t>(p[i])) << (8 * i));
    }
    return v;
}

void writeU32(std::ofstream *out, uint32_t v) {
    unsigned char b[4];
    for (int i = 0; i < 4; ++i) {
        b[i] = static_cast<unsigned char>(((v) >> (8 * i)) & (0xFFU));
    }
    out->write(reinterpret_cast<char *>(b), 4);
}

void writeU64(std::ofstream *out, uint64_t v) {
    unsigned char b[8];
    for (int i = 0; i < 8; ++i) {
        b[i] = static_cast<unsigned char>(((v) >> (8 * i)) & (0xFFU));
    }
    out->write(reinterpret_cast<char *>(b), 8);
}

void writeF64(std::ofstream *out, double v) {
    unsigned char b[8];
    (void)std::memcpy(b, &v, 8);
    out->write(reinterpret_cast<char *>(b), 8);
}

bool fileExists(const std::string &path) {
    std::ifstream in(path.c_str(), std::ios::binary);
    return static_cast<bool>(in);
}

/**
 * 路径形如 records/plugins/sample.echo/20260928_153000_123.plg。
 * 同一毫秒再打开一次时加 _2，不覆盖上一份。
 */
std::string makePluginPath(const std::string &directory, const std::string &pluginId) {
    std::string dir = directory.empty() ? std::string("records/plugins") : directory;
    if ((!(dir.empty())) && (dir[dir.size() - 1] != '/') && (dir[dir.size() - 1] != '\\')) {
        dir.push_back('/');
    }
    dir += sanitizeId(pluginId);
    dir.push_back('/');
    const int64_t wallMs = wallNowMs();
    const std::time_t sec = static_cast<std::time_t>(wallMs / 1000);
    int ms = static_cast<int>(wallMs % 1000);
    if (ms < 0) {
        ms = -ms;
    }
    std::tm localTime;
    (void)std::memset(&localTime, 0, sizeof(localTime));
#if defined(_WIN32)
    localtime_s(&localTime, &sec);
#else
    localtime_r(&sec, &localTime);
#endif
    char stamp[32];
    (void)std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d_%02d%02d%02d_%03d", localTime.tm_year + 1900,
                  localTime.tm_mon + 1, localTime.tm_mday, localTime.tm_hour, localTime.tm_min,
                  localTime.tm_sec, ms);
    std::string path = dir + stamp + ".plg";
    if (!(fileExists(path))) {
        return path;
    }
    for (int n = 2; n < 1000; ++n) {
        path = dir + stamp + "_" + std::to_string(static_cast<long long>(n)) + ".plg";
        if (!(fileExists(path))) {
            return path;
        }
    }
    return dir + std::string(stamp) + "_overflow.plg";
}

/** 清单和引擎的 runs.txt 分开。首行必须是 # simplugin-catalog 1。 */
void appendCatalog(const std::string &directory, const std::string &pluginId, const std::string &filePath) {
    std::string dir = directory.empty() ? std::string("records/plugins") : directory;
    if ((!(dir.empty())) && (dir[dir.size() - 1] != '/') && (dir[dir.size() - 1] != '\\')) {
        dir.push_back('/');
    }
    const std::string catalog = dir + "plugin-catalog.txt";
    mkdirParent(catalog);
    std::ifstream in(catalog.c_str());
    std::string old;
    if (in) {
        old.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::ofstream out(catalog.c_str(), (std::ios::binary) | (std::ios::trunc));
    if (!(out)) {
        return;
    }
    if ((old.empty()) || (old.compare(0, std::strlen(kCatalogHeader), kCatalogHeader) != 0)) {
        out << kCatalogHeader << "\n";
    } else {
        out << old;
        if ((!(old.empty())) && (old[old.size() - 1] != '\n')) {
            out << '\n';
        }
    }
    out << wallNowMs() << '\t' << sanitizeId(pluginId) << '\t' << filePath << '\n';
}

/** 类型名为空表示不过滤类型。tEndSec < 0 表示不设仿真时刻上限。 */
bool keepObject(const PluginObject &obj, const std::string &typeName, double tBeginSec, double tEndSec) {
    if ((!(typeName.empty())) && (obj.typeName != typeName)) {
        return false;
    }
    if (obj.simTimeSec + 1e-9 < tBeginSec) {
        return false;
    }
    if ((tEndSec >= 0.0) && (obj.simTimeSec > tEndSec + 1e-9)) {
        return false;
    }
    return true;
}

/** 从 offset 解一条。CRC 不对返回 false，*next 是下一条的起点。 */
bool readOne(const std::vector<unsigned char> &file, uint64_t offset, PluginObject *obj, uint64_t *next) {
    if (offset + 4 + 8 + 8 + 4 > file.size()) {
        return false;
    }
    const unsigned char *p = file.data() + static_cast<std::size_t>(offset);
    if (readU32(p) != kRecordMagic) {
        return false;
    }
    p += 4;
    (void)std::memcpy(&obj->simTimeSec, p, 8);
    p += 8;
    (void)std::memcpy(&obj->wallMs, p, 8);
    p += 8;
    const uint32_t idLen = readU32(p);
    p += 4;
    if (static_cast<std::size_t>(p - file.data()) + idLen > file.size()) {
        return false;
    }
    obj->pluginId.assign(reinterpret_cast<const char *>(p), idLen);
    p += idLen;
    if (static_cast<std::size_t>(p - file.data()) + 4 > file.size()) {
        return false;
    }
    const uint32_t typeLen = readU32(p);
    p += 4;
    if (static_cast<std::size_t>(p - file.data()) + typeLen + 4 > file.size()) {
        return false;
    }
    obj->typeName.assign(reinterpret_cast<const char *>(p), typeLen);
    p += typeLen;
    const uint32_t payloadLen = readU32(p);
    p += 4;
    if (static_cast<std::size_t>(p - file.data()) + payloadLen + 4 > file.size()) {
        return false;
    }
    obj->payload.assign(p, p + payloadLen);
    p += payloadLen;
    const uint32_t stored = readU32(p);
    p += 4;
    const uint32_t actual = io::crc32(obj->payload.empty() ? nullptr : obj->payload.data(), obj->payload.size());
    if (stored != actual) {
        return false;
    }
    *next = static_cast<uint64_t>(p - file.data());
    return true;
}

}  // namespace

class PluginDataStore::Impl {
public:
    Impl(void) : openFlag(false), mu() {}

    bool openFlag;
    std::string pluginId;
    std::string directory;
    std::string path;
    std::string lastError;
    std::vector<PluginObject> rows;                         // close 之前查询用这份，不读未封口的文件
    mutable std::mutex mu;
    std::ofstream file;
};

PluginDataStore::PluginDataStore(void) : impl_(new Impl()) {}

PluginDataStore::~PluginDataStore(void) {
    (void)close();
    delete impl_;
    impl_ = nullptr;
}

bool PluginDataStore::open(const std::string &pluginId, const std::string &directory) {
    std::lock_guard<std::mutex> lock(impl_->mu);             // 和 append/query 互斥，避免写到一半被读
    if (impl_->openFlag) {
        impl_->lastError = "插件记录已经打开";
        return false;
    }
    if (pluginId.empty()) {
        impl_->lastError = "插件 ID 不能为空";
        return false;
    }
    impl_->pluginId = pluginId;                             // 每条记录都带上这个 ID，查的时候能对上是谁写的
    impl_->directory = directory.empty() ? std::string("records/plugins") : directory;
    impl_->path = makePluginPath(impl_->directory, pluginId);  // 时间戳文件名，和引擎 .srec 不重名
    mkdirParent(impl_->path);
    impl_->file.open(impl_->path.c_str(), (std::ios::binary) | (std::ios::trunc));
    if (!(impl_->file)) {
        impl_->lastError = "打不开插件记录文件";
        return false;
    }
    unsigned char header[kHeaderBytes];
    (void)std::memset(header, 0, sizeof(header));
    (void)std::memcpy(header, kFileMagic, 8);                      // SIMPLG01，引擎查询看到这个魔数会拒绝
    header[8] = static_cast<unsigned char>((kVersion) & (0xFFU));
    impl_->file.write(reinterpret_cast<char *>(header), kHeaderBytes);
    impl_->rows.clear();
    impl_->lastError.clear();
    impl_->openFlag = true;
    appendCatalog(impl_->directory, pluginId, impl_->path);  // plugin-catalog.txt，不是 runs.txt
    return true;
}

bool PluginDataStore::append(const std::string &typeName, double simTimeSec,
                             const std::vector<unsigned char> &payload) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!(impl_->openFlag)) {
        impl_->lastError = "插件记录还没有打开";
        return false;
    }
    // 不看 Recorder 的暂停标志。插件自己决定什么时候记。
    PluginObject obj;
    obj.pluginId = impl_->pluginId;
    obj.typeName = typeName;                                // 查询时按这个类型名过滤
    obj.simTimeSec = simTimeSec;                            // 插件传入的仿真秒，本库不改写
    obj.wallMs = wallNowMs();
    obj.payload = payload;                                  // 已经序列化好的正文，这里原样落盘
    writeU32(&impl_->file, kRecordMagic);                   // 每条以 PLG1 开头，和引擎帧魔数不同
    writeF64(&impl_->file, obj.simTimeSec);
    writeU64(&impl_->file, static_cast<uint64_t>(obj.wallMs));
    writeU32(&impl_->file, static_cast<uint32_t>(obj.pluginId.size()));
    impl_->file.write(obj.pluginId.data(), static_cast<std::streamsize>(obj.pluginId.size()));
    writeU32(&impl_->file, static_cast<uint32_t>(obj.typeName.size()));
    impl_->file.write(obj.typeName.data(), static_cast<std::streamsize>(obj.typeName.size()));
    writeU32(&impl_->file, static_cast<uint32_t>(obj.payload.size()));
    if (!(obj.payload.empty())) {
        impl_->file.write(reinterpret_cast<const char *>(obj.payload.data()),
                          static_cast<std::streamsize>(obj.payload.size()));
    }
    writeU32(&impl_->file, io::crc32(obj.payload.empty() ? nullptr : obj.payload.data(), obj.payload.size()));
    impl_->file.flush();                                    // 进程意外退出时，已追加的条还在文件里
    if (!(impl_->file)) {
        impl_->lastError = "写插件记录失败";
        return false;
    }
    impl_->rows.push_back(std::move(obj));                  // 封口前的查询读这份，不读未完成的文件尾
    impl_->lastError.clear();
    return true;
}

bool PluginDataStore::close(void) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (!(impl_->openFlag)) {
        return true;                                        // 重复 close 不算失败
    }
    std::vector<unsigned char> index;
    index.insert(index.end(), kIndexMagic, kIndexMagic + 8);
    io::appendU32(&index, static_cast<uint32_t>(impl_->rows.size()));
    // 索引只记条数。查询时从文件头顺序读到索引起点，再用类型和时刻过滤。
    const std::streampos indexPos = impl_->file.tellp();
    impl_->file.write(reinterpret_cast<char *>(index.data()), static_cast<std::streamsize>(index.size()));
    unsigned char footer[kFooterBytes];
    (void)std::memset(footer, 0, sizeof(footer));
    (void)std::memcpy(footer, kFooterMagic, 8);
    const uint64_t pos = static_cast<uint64_t>(indexPos);
    const uint32_t bytes = static_cast<uint32_t>(index.size());
    const uint32_t crc = io::crc32(index.data(), index.size());
    const uint32_t count = static_cast<uint32_t>(impl_->rows.size());
    (void)std::memcpy(footer + 8, &pos, 8);
    (void)std::memcpy(footer + 16, &bytes, 4);
    (void)std::memcpy(footer + 20, &count, 4);
    (void)std::memcpy(footer + 24, &crc, 4);
    impl_->file.write(reinterpret_cast<char *>(footer), kFooterBytes);
    impl_->file.flush();
    impl_->file.close();
    impl_->openFlag = false;
    impl_->lastError.clear();
    return true;
}

bool PluginDataStore::isOpen(void) const { return impl_->openFlag; }

std::string PluginDataStore::path(void) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->path;
}

std::string PluginDataStore::lastError(void) const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->lastError;
}

bool PluginDataStore::query(const std::string &typeName, double tBeginSec, double tEndSec,
                            std::vector<PluginObject> *out) const {
    if (!(out)) {
        return false;
    }
    out->clear();
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (impl_->openFlag) {                                  // 文件尾还没写，只能查内存副本
        for (std::size_t i = 0; i < impl_->rows.size(); ++i) {
            if (keepObject(impl_->rows[i], typeName, tBeginSec, tEndSec)) {
                out->push_back(impl_->rows[i]);
            }
        }
        return true;
    }
    if (impl_->path.empty()) {
        return false;
    }
    std::string error;
    return queryPluginFile(impl_->path, typeName, tBeginSec, tEndSec, out, &error);
}

/** 类型名和正文各带一个长度前缀。字段顺序就是反序列化顺序，不要调换。 */
bool serializePluginPayload(const std::string &typeName, const std::string &text,
                            std::vector<unsigned char> *out) {
    if (!(out)) {
        return false;
    }
    out->clear();
    io::appendStr(out, typeName);
    io::appendStr(out, text);
    return true;
}

bool deserializePluginPayload(const std::vector<unsigned char> &payload, std::string *typeName,
                              std::string *text) {
    if ((!(typeName)) || (!(text))) {
        return false;
    }
    io::Cursor cur(payload.data(), payload.size());
    return (cur.str(typeName)) && (cur.str(text));
}

bool queryPluginFile(const std::string &path, const std::string &typeName, double tBeginSec, double tEndSec,
                     std::vector<PluginObject> *out, std::string *error) {
    if (!(out)) {
        if (error) {
            *error = "没有输出容器";
        }
        return false;
    }
    out->clear();
    std::ifstream in(path.c_str(), std::ios::binary);
    if (!(in)) {
        if (error) {
            *error = "打不开插件记录";
        }
        return false;
    }
    std::vector<unsigned char> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.size() < kHeaderBytes + kFooterBytes) {
        if (error) {
            *error = "插件记录太短";
        }
        return false;
    }
    if (std::memcmp(file.data(), kFileMagic, 8) != 0) {
        if (error) {
            *error = "不是插件记录文件";          // 引擎 .srec 走这里被拒绝
        }
        return false;
    }
    if (readU32(file.data() + 8) != kVersion) {
        if (error) {
            *error = "插件记录版本不支持";
        }
        return false;
    }
    const unsigned char *footer = file.data() + file.size() - kFooterBytes;
    if (std::memcmp(footer, kFooterMagic, 8) != 0) {
        if (error) {
            *error = "插件记录文件尾损坏";
        }
        return false;
    }
    const uint64_t indexOffset = readU64(footer + 8);
    const uint32_t indexBytes = readU32(footer + 16);
    const uint32_t storedCrc = readU32(footer + 24);
    if ((indexOffset + indexBytes > file.size()) || (io::crc32(file.data() + static_cast<std::size_t>(indexOffset),
                                                            indexBytes) != storedCrc)) {
        if (error) {
            *error = "插件记录索引校验失败";
        }
        return false;
    }
    uint64_t cursor = kHeaderBytes;
    while (cursor + 4 <= indexOffset) {
        PluginObject obj;
        uint64_t next = 0;
        if ((!(readOne(file, cursor, &obj, &next))) || (next <= cursor) || (next > indexOffset)) {
            if (error) {
                *error = "插件记录有一条校验失败";
            }
            out->clear();
            return false;
        }
        cursor = next;
        if (keepObject(obj, typeName, tBeginSec, tEndSec)) {
            out->push_back(std::move(obj));
        }
    }
    if (error) {
        error->clear();
    }
    return true;
}

}  // namespace simrecord
