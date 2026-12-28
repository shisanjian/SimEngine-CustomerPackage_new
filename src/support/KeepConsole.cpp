/**
 * @file KeepConsole.cpp
 * @brief 从 VS2022 启动时，程序跑完后留下控制台，直到按下 Ctrl+C。
 *
 * 只认环境变量 SIMENGINE_KEEP_CONSOLE=1。这个变量写在各可执行工程的调试环境里。
 * 脚本、ctest 和直接双击没有这个变量，进程照常退出，避免整批测试停在第一个程序上。
 * 断点仍打在原来的 exe 上，不经过另外的包装进程。
 *
 * 源码按 UTF-8 编译进程序。Windows 控制台默认是 GBK，中文会显示成乱码。
 * 各可执行工程都链了本文件，启动时把控制台改成 UTF-8，事件、登录、日志等测试同一处理。
 */

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace {

std::atomic<int> g_closeRequested(0);

#if defined(_WIN32)
/** @brief main 之前执行，保证第一行中文就已经按 UTF-8 解释。 */
void enableUtf8Console(void) __attribute__((constructor(101)));
void enableUtf8Console(void) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((output == nullptr) || (output == INVALID_HANDLE_VALUE)) {
        return;
    }
    CONSOLE_FONT_INFOEX font;
    (void)std::memset(&font, 0, sizeof(font));
    font.cbSize = sizeof(font);
    if (!(GetCurrentConsoleFontEx(output, FALSE, &font))) {
        return;
    }
    // 点阵字体没有汉字字形。换成雅黑，避免代码页改对以后仍是方框。
    if (((font.FontFamily) & (TMPF_TRUETYPE)) != 0) {
        return;
    }
    font.FontFamily = FF_DONTCARE;
    font.FontWeight = FW_NORMAL;
    font.dwFontSize.X = 0;
    font.dwFontSize.Y = 16;
    const wchar_t *face = L"Microsoft YaHei";
    for (int i = 0; (i < LF_FACESIZE - 1) && (face[i] != L'\0'); ++i) {
        font.FaceName[i] = face[i];
        font.FaceName[i + 1] = L'\0';
    }
    SetCurrentConsoleFontEx(output, FALSE, &font);
}
#endif

#if defined(_WIN32)
BOOL WINAPI onConsoleCtrl(DWORD type) {
    if ((type == CTRL_C_EVENT) || (type == CTRL_BREAK_EVENT) || (type == CTRL_CLOSE_EVENT)) {
        g_closeRequested.store(1);
        return TRUE;
    }
    return FALSE;
}
#else
void onSigInt(int) { g_closeRequested.store(1); }
#endif

bool keepConsoleRequested(void) {
    const char *value = std::getenv("SIMENGINE_KEEP_CONSOLE");
    return (value != nullptr) && (value[0] == '1') && (value[1] == '\0');
}

void waitUntilCtrlC(void) {
    if (!(keepConsoleRequested())) {
        return;
    }
#if defined(_WIN32)
    if (GetConsoleWindow() == nullptr) {
        return;
    }
    SetConsoleCtrlHandler(onConsoleCtrl, TRUE);
#else
    if (!(isatty(STDIN_FILENO))) {
        return;
    }
    std::signal(SIGINT, onSigInt);
#endif
    std::cout << "\n运行结束。按 Ctrl+C 关闭此窗口。" << std::endl;
    while (g_closeRequested.load() == 0) {
#if defined(_WIN32)
        Sleep(200);
#else
        pause();
#endif
    }
}

/** @brief main 返回之后才析构，所以测试结果和程序自己的输出都已经打完。 */
struct KeepConsole {
    ~KeepConsole(void) { waitUntilCtrlC(); }
};

KeepConsole g_keepConsole;

}  // namespace
