#include "main_window.h"
#include "media_worker.h"

#include <windows.h>

#include <cstdio>

#include <QApplication>
#include <QMetaObject>

#include <fmt/format.h>

static MainWindow* g_mainWindow{nullptr};

static BOOL WINAPI ConsoleCtrlHandler(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) {
        return FALSE;
    }

    fmt::print("\nShutting down...\n");
    if (!g_mainWindow) {
        return FALSE;  // not initialized yet — let the default handler terminate
    }

    // 控制台处理线程与 UI 线程不同：经 Qt 队列投递到 UI 线程关闭
    QMetaObject::invokeMethod(g_mainWindow,
        []() { g_mainWindow->requestShutdown(); },
        Qt::QueuedConnection);

    // 优雅关闭需要 Qt 事件循环去处理 close。若事件循环被卡死，则超时强制退出，
    // 保证 Ctrl+C 始终能结束进程。该处理器运行在控制台子系统线程上，独立于主线程。
    Sleep(2000);
    ExitProcess(0);
    return TRUE;  // unreachable
}

int main(int argc, char* argv[]) {
    // 日志输出即时可见（重定向到文件时不被缓冲）
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    // 必须先于 QApplication：Qt 平台插件可能自行初始化 STA，
    // 若它先初始化 MTA，后续 STA 会失败（RPC_E_CHANGED_MODE）。
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    QApplication app(argc, argv);

    MainWindow w;
    g_mainWindow = &w;

    w.show();            // showEvent -> InitComposition()
    w.startReceiver();   // 启动媒体线程（依赖已初始化的 Compositor）

    fmt::print("Press Ctrl+C to stop\n");
    int rc = app.exec();

    w.stopReceiver();    // 通知媒体线程退出并 join
    g_mainWindow = nullptr;
    winrt::uninit_apartment();
    return rc;
}
