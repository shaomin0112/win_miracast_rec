#pragma once

#include <windows.h>
#include <DispatcherQueue.h>

#include <atomic>
#include <map>
#include <thread>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Miracast.h>
#include <winrt/Windows.Media.Core.h>          // 须在 Playback 之前：AudioTrack 类型供 MediaPlaybackItem 使用
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.UI.Composition.h>

namespace wm = winrt::Windows::Media::Miracast;
namespace wmp = winrt::Windows::Media::Playback;
namespace wuc = winrt::Windows::UI::Composition;

class MainWindow;

// 媒体线程：独占 MiracastReceiverSession + MediaPlayer + 本线程 DispatcherQueue。
// 所有媒体事件与拆除都在这里发生，UI 线程永不接触媒体 API，从而杜绝窗口无响应。
// 与 UI 线程的唯一通信是经 Qt 队列投递的 CompositionSurface / 清空通知。
class MediaWorker {
public:
    MediaWorker() = default;
    ~MediaWorker();

    MediaWorker(const MediaWorker&) = delete;
    MediaWorker& operator=(const MediaWorker&) = delete;

    bool Start(MainWindow* ui, wuc::Compositor const& compositor);
    void Stop();

private:
    static void ThreadMain(MediaWorker* self);
    void ShutdownMedia();
    int findSlotId(wm::MiracastReceiverConnection const& conn) const;

    void OnConnectionCreated(
        wm::MiracastReceiverSession const& session,
        wm::MiracastReceiverConnectionCreatedEventArgs const& args);
    void OnMediaSourceCreated(
        wm::MiracastReceiverSession const& session,
        wm::MiracastReceiverMediaSourceCreatedEventArgs const& args);
    void OnDisconnected(
        wm::MiracastReceiverSession const& session,
        wm::MiracastReceiverDisconnectedEventArgs const& args);

    MainWindow* m_ui{nullptr};
    wuc::Compositor m_compositor{nullptr};

    std::thread m_thread;
    DWORD m_threadId{0};
    std::atomic<bool> m_running{false};

    winrt::com_ptr<ABI::Windows::System::IDispatcherQueueController> m_dqController;

    wm::MiracastReceiver m_receiver{nullptr};
    wm::MiracastReceiverSession m_session{nullptr};

    // 多源：每个连接一个 slot，各自持有 connection 与 MediaPlayer
    std::map<int, wm::MiracastReceiverConnection> m_connections;
    std::map<int, wmp::MediaPlayer> m_players;
    int m_nextSlotId{0};

    wm::MiracastReceiverSession::ConnectionCreated_revoker m_connectionCreatedRevoker;
    wm::MiracastReceiverSession::MediaSourceCreated_revoker m_mediaSourceCreatedRevoker;
    wm::MiracastReceiverSession::Disconnected_revoker m_disconnectedRevoker;
};
