#pragma once

/**
 * @file PluginDataStore.h
 * @brief 外部插件自己的数据记录。和仿真引擎的 .srec 分开存、分开查。
 *
 * 仿真过程记录不走这里。插件要留痕时写日志。
 * 每个插件一个目录、一种文件（.plg）。不会写进引擎正在录的那份记录。
 *
 * 使用示例：
 *   simrecord::PluginDataStore store;
 *   store.open("sample.echo", "records/plugins");
 *   std::vector<unsigned char> bytes;
 *   simrecord::serializePluginPayload("note", "hello", &bytes);
 *   store.append("EchoNote", 1.5, bytes);
 *   store.close();
 *   std::vector<simrecord::PluginObject> rows;
 *   store.query("EchoNote", 0.0, -1.0, &rows);
 */

#include "simrecord/Export.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simrecord {

/** @brief 插件写下的一条对象。payload 由插件自己序列化，本库只负责原样存取。 */
struct PluginObject {
    std::string pluginId;
    std::string typeName;
    double simTimeSec = 0.0;
    int64_t wallMs = 0;
    std::vector<unsigned char> payload;
};

/** @brief 把类型名和正文字节打成一段，便于插件先序列化再 append。 */
SIMRECORD_API bool serializePluginPayload(const std::string &typeName, const std::string &text,
                                          std::vector<unsigned char> *out);

/** @brief 从 append 时存下的 payload 解出类型名和正文。字节不够则失败。 */
SIMRECORD_API bool deserializePluginPayload(const std::vector<unsigned char> &payload, std::string *typeName,
                                            std::string *text);

/**
 * @brief 一个插件的记录文件。不要和 Recorder 混用。
 * 打开期间 query 读的是内存里已经 append 的条目；close 之后读磁盘上的 .plg。
 */
class SIMRECORD_API PluginDataStore {
public:
    PluginDataStore(void);
    ~PluginDataStore(void);

    /**
     * @brief 在 directory/<pluginId>/ 下按墙钟时间戳新建 .plg。
     * 同时往 directory/plugin-catalog.txt 追加一行，不写引擎的 runs.txt。
     */
    bool open(const std::string &pluginId, const std::string &directory);

    /** @brief 追加一条。仿真可以正在跑，这里不看录制暂停标志。 */
    bool append(const std::string &typeName, double simTimeSec, const std::vector<unsigned char> &payload);

    bool close(void);     ///< 写上索引和文件尾。没打开时直接成功
    bool isOpen(void) const;
    std::string path(void) const;
    std::string lastError(void) const;

    /**
     * @brief 按类型名和仿真时刻过滤。typeName 空表示全部。tEndSec < 0 表示不设上限。
     * 打开着就查内存；已经 close 就查 path() 指向的文件。
     */
    bool query(const std::string &typeName, double tBeginSec, double tEndSec,
               std::vector<PluginObject> *out) const;

private:
    PluginDataStore(const PluginDataStore &);
    PluginDataStore &operator=(const PluginDataStore &);

    class Impl;
    Impl *impl_;
};

/** @brief 直接查一个已经 close 的 .plg。引擎的 .srec 会被拒绝。 */
SIMRECORD_API bool queryPluginFile(const std::string &path, const std::string &typeName, double tBeginSec,
                                   double tEndSec, std::vector<PluginObject> *out, std::string *error);

}  // namespace simrecord
