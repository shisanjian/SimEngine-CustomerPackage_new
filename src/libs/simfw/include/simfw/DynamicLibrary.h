#pragma once

/**
 * @file DynamicLibrary.h
 * @brief 动态库装载小工具
 *
 * Windows：LoadLibrary / GetProcAddress / FreeLibrary
 * Linux  ：dlopen / dlsym / dlclose
 *
 * 插件框架用它打开 .dll，再取出 simfw_create_plugin 等函数指针。
 */

#include "simfw/Export.h"
#include "simfw/Status.h"

#include <string>

namespace simfw {

class SIMFW_API DynamicLibrary {
public:
    /** @brief 构造空句柄的动态库包装。 */
    DynamicLibrary(void);
    /** @brief 析构时关闭并卸载已打开的库。 */
    ~DynamicLibrary(void);

    /** @brief 打开动态库文件。失败时 Result 里有原因。 */
    Result open(const std::string &path);

    /** @brief 关闭并卸载动态库。 */
    void close(void);

    /**
     * @brief 放弃句柄但不卸载。
     *
     * 某些库（如带 OMNeT 的插件）在 FreeLibrary 时会因静态析构崩溃，
     * 这时用 detach：进程退出时交给操作系统回收即可。
     */
    void detach(void);

    /** @brief 是否已成功打开动态库。 */
    bool isOpen(void) const { return handle_ != nullptr; }

    /** @brief 按符号名取函数/变量地址；找不到返回空指针。 */
    void *symbol(const char *name) const;

    /** @brief 返回打开时使用的路径。 */
    const std::string &path(void) const { return path_; }

private:
    /** @brief 禁止拷贝构造。 */
    DynamicLibrary(const DynamicLibrary &);
    /** @brief 禁止拷贝赋值。 */
    DynamicLibrary &operator=(const DynamicLibrary &);

    void *handle_;      ///< OS 句柄（HMODULE 或 void*）
    std::string path_;  ///< 打开时的路径，便于报错
};

}  // namespace simfw
