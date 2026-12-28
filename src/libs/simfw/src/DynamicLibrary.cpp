/**
 * @file DynamicLibrary.cpp
 * @brief 动态库装载实现（Windows / Linux）
 *
 * 新手提示：
 * - “动态库”就是运行时再打开的 .dll/.so，不是链接时写死的静态库。
 * - open() 成功后，用 symbol("函数名") 取出函数地址，再转换成函数指针调用。
 */

#include "simfw/DynamicLibrary.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace simfw {

// 构造空的动态库包装对象。
DynamicLibrary::DynamicLibrary(void) : handle_(nullptr) {}

// 析构时关闭并卸载已打开的动态库。
DynamicLibrary::~DynamicLibrary(void) {
    // 析构时默认关闭；若之前调用过 detach()，handle_ 已是空，不会卸载
    close();
}

// 打开指定路径的动态库文件。
Result DynamicLibrary::open(const std::string &path) {
    close(); // 若之前打开过别的库，先关掉
#if defined(_WIN32)
    // LoadLibraryA：按 ANSI 路径加载 DLL
    HMODULE mod = LoadLibraryA(path.c_str());
    if (!(mod)) {
        return Result::error(Status::Failed, "LoadLibrary failed: " + path);
    }
    handle_ = reinterpret_cast<void *>(mod);
#else
    // RTLD_NOW：立刻解析所有符号；RTLD_LOCAL：符号不暴露给后来的库
    void *mod = dlopen(path.c_str(), (RTLD_NOW) | (RTLD_LOCAL));
    if (!(mod)) {
        const char *err = dlerror();
        return Result::error(Status::Failed, err ? err : ("dlopen failed: " + path));
    }
    handle_ = mod;
#endif
    path_ = path;
    return Result::success();
}

// 关闭并卸载当前动态库。
void DynamicLibrary::close(void) {
    if (!(handle_)) {
        return;
    }
#if defined(_WIN32)
    (void)FreeLibrary(reinterpret_cast<HMODULE>(handle_));
#else
    (void)dlclose(handle_);
#endif
    handle_ = nullptr;
    path_.clear();
}

// 放弃句柄所有权但不真正卸载库。
void DynamicLibrary::detach(void) {
    // 只清空指针，不调用 FreeLibrary/dlclose
    handle_ = nullptr;
    path_.clear();
}

// 按符号名解析并返回函数或变量地址。
void *DynamicLibrary::symbol(const char *name) const {
    if ((!(handle_)) || (!(name))) {
        return nullptr;
    }
#if defined(_WIN32)
    return reinterpret_cast<void *>(GetProcAddress(reinterpret_cast<HMODULE>(handle_), name));
#else
    return dlsym(handle_, name);
#endif
}

}  // namespace simfw
