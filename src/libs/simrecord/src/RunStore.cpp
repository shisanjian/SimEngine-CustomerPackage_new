/**
 * @file RunStore.cpp
 * @brief 运行摘要的文本实现，以及不连接数据库的占位。
 */

#include "simrecord/RunStore.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>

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

const char *kHeader = "# simrecord-runs 1";

void mkdirParent(const std::string &filePath) {
    std::string cur;
    for (std::size_t i = 0; i < filePath.size(); ++i) {
        cur.push_back(filePath[i] == '\\' ? '/' : filePath[i]);
        if ((cur.back() != '/') || (cur.size() <= 1)) {
            continue;
        }
        const std::string dir = cur.substr(0, cur.size() - 1);
#if defined(_WIN32)
        if ((dir.size() == 2) && (dir[1] == ':')) {
            continue;
        }
        _mkdir(dir.c_str());
#else
        mkdir(dir.c_str(), 0755);  /* octal */
#endif
    }
}

std::string sanitize(const std::string &text) {
    std::string out = text;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if ((out[i] == '\t') || (out[i] == '\n') || (out[i] == '\r')) {
            out[i] = ' ';                                // 字段分隔符不能出现在内容里
        }
    }
    return out;
}

}  // namespace

FileRunStore::FileRunStore(const std::string &path) : path_(path) {}

FileRunStore::~FileRunStore(void) {}

bool FileRunStore::append(const RunRecord &record) {
    const std::vector<RunRecord> existing = load();     // 先读旧的，避免把文件头弄丢
    if ((!(lastError_.empty())) && (!(existing.empty()))) {
        return false;
    }
    mkdirParent(path_);
    std::ofstream out(path_.c_str(), (std::ios::binary) | (std::ios::trunc));
    if (!(out)) {
        lastError_ = "写不了运行记录";
        return false;
    }
    out << kHeader << "\n";
    std::vector<RunRecord> all = existing;
    all.push_back(record);
    for (std::size_t i = 0; i < all.size(); ++i) {
        out << all[i].wallMs << '\t' << sanitize(all[i].operatorName) << '\t'
            << sanitize(all[i].scenario) << '\t' << sanitize(all[i].recordFile) << '\t'
            << sanitize(all[i].topic) << '\n';
    }
    lastError_.clear();
    return out.good();
}

std::vector<RunRecord> FileRunStore::load(void) const {
    lastError_.clear();
    std::vector<RunRecord> rows;
    std::ifstream in(path_.c_str());
    if (!(in)) {                                           // 还没有运行记录文件
        return rows;
    }
    std::string line;
    if (!(std::getline(in, line))) {
        return rows;
    }
    if ((!(line.empty())) && (line[line.size() - 1] == '\r')) {
        line.erase(line.size() - 1);
    }
    if (line != kHeader) {
        lastError_ = "运行记录文件头不对";
        return rows;
    }
    while (std::getline(in, line)) {
        if ((!(line.empty())) && (line[line.size() - 1] == '\r')) {
            line.erase(line.size() - 1);
        }
        if (line.empty()) {
            continue;
        }
        std::string fields[5];
        int n = 0;
        std::size_t start = 0;
        for (std::size_t i = 0; (i <= line.size()) && (n < 5); ++i) {
            if ((i == line.size()) || (line[i] == '\t')) {
                fields[n] = line.substr(start, i - start);
                ++n;
                start = i + 1;
            }
        }
        if ((n != 4) && (n != 5)) {                          // 旧文件只有四列，没有主题
            lastError_ = "运行记录有一行字段数不对";
            rows.clear();
            return rows;
        }
        RunRecord row;
        row.wallMs = static_cast<int64_t>(std::strtoll(fields[0].c_str(), 0, 10));
        row.operatorName = fields[1];
        row.scenario = fields[2];
        row.recordFile = fields[3];
        row.topic = (n == 5) ? fields[4] : std::string();
        rows.push_back(row);
    }
    return rows;
}

bool FileRunStore::isConnected(void) const { return true; }

std::string FileRunStore::lastError(void) const { return lastError_; }

DatabaseRunStore::DatabaseRunStore(void) : lastError_("数据库未连接") {}

DatabaseRunStore::~DatabaseRunStore(void) {}

bool DatabaseRunStore::append(const RunRecord &record) {
    (void)record;
    lastError_ = "数据库未连接";
    return false;
}

std::vector<RunRecord> DatabaseRunStore::load(void) const { return std::vector<RunRecord>(); }

bool DatabaseRunStore::isConnected(void) const { return false; }

std::string DatabaseRunStore::lastError(void) const { return lastError_; }

}  // namespace simrecord
