#include "media_worker.h"
#include "main_window.h"

#include <QMetaObject>

#include <fmt/format.h>

namespace {
// WM_APP 范围内的自定义消息：通知媒体线程退出消息泵
constexpr UINT WM_APP_SHUTDOWN = WM_APP + 1;
}

using namespace winrt::Windows::Media::Miracast;
using namespace winrt::Windows::Media::Playback;

MediaWorker::~MediaWorker() {
    Stop();
}

bool MediaWorker::Start(MainWindow* ui, wuc::Compositor const& compositor) {
    if (m_running) {
        return true;
    }
    m_ui = ui;
    m_compositor = compositor;
    m_running = true;
    m_thread = std::thread(&MediaWorker::ThreadMain, this);
    return true;
}

void MediaWorker::Stop() {
    if (m_thread.joinable()) {
        // 等线程进入消息泵（m_threadId 设置后）再投递退出消息，避免丢消息后 join 卡死
        int waited = 0;
        while (m_threadId == 0 && m_running && waited < 5000) {
            Sleep(1);
            ++waited;
        }
        if (m_threadId != 0) {
            PostThreadMessageW(m_threadId, WM_APP_SHUTDOWN, 0, 0);
        }
        m_thread.join();
    }
    m_running = false;
}

void MediaWorker::ThreadMain(MediaWorker* self) {
    bool aptInited = false;
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        aptInited = true;
    } catch (const winrt::hresult_error& e) {
        fmt::print("[MediaWorker] init_apartment failed: {}\n", winrt::to_string(e.message()));
        self->m_running = false;
        return;
    }

    // 本线程 DispatcherQueue：Miracast 会话事件依赖它
    DispatcherQueueOptions options{
        sizeof(DispatcherQueueOptions),
        DQTYPE_THREAD_CURRENT,
        DQTAT_COM_STA
    };
    HRESULT hr = CreateDispatcherQueueController(options, self->m_dqController.put());
    if (FAILED(hr)) {
        fmt::print("[MediaWorker] CreateDispatcherQueueController failed: 0x{:x}\n", static_cast<unsigned>(hr));
        if (aptInited) {
            winrt::uninit_apartment();
        }
        self->m_running = false;
        return;
    }

    self->m_threadId = GetCurrentThreadId();
    fmt::print("[MediaWorker] thread started, id={}\n", self->m_threadId);

    try {
        self->m_receiver = MiracastReceiver();
        auto status = self->m_receiver.GetStatus();
        fmt::print("[MediaWorker] WiFi status: {}\n", static_cast<int>(status.WiFiStatus()));
        fmt::print("[MediaWorker] Listening status: {}\n", static_cast<int>(status.ListeningStatus()));

        self->m_session = self->m_receiver.CreateSession(nullptr);

        self->m_connectionCreatedRevoker = self->m_session.ConnectionCreated(
            winrt::auto_revoke, { self, &MediaWorker::OnConnectionCreated });
        self->m_mediaSourceCreatedRevoker = self->m_session.MediaSourceCreated(
            winrt::auto_revoke, { self, &MediaWorker::OnMediaSourceCreated });
        self->m_disconnectedRevoker = self->m_session.Disconnected(
            winrt::auto_revoke, { self, &MediaWorker::OnDisconnected });

        // Fire-and-forget：不阻塞 StartAsync
        self->m_session.StartAsync();
        fmt::print("[MediaWorker] Miracast receiver started\n");
    } catch (const winrt::hresult_error& e) {
        fmt::print("[MediaWorker] WinRT error: {}\n", winrt::to_string(e.message()));
    }

    // 消息泵：排空本线程 DispatcherQueue，直到收到 WM_APP_SHUTDOWN
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.hwnd == nullptr && msg.message == WM_APP_SHUTDOWN) {
            // 泵仍活着时完成所有媒体拆除，避免 Close() 卡死
            self->ShutdownMedia();
            PostQuitMessage(0);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    self->m_dqController = nullptr;
    if (aptInited) {
        winrt::uninit_apartment();
    }
    self->m_running = false;
    fmt::print("[MediaWorker] thread exited\n");
}

void MediaWorker::ShutdownMedia() {
    m_connectionCreatedRevoker.revoke();
    m_mediaSourceCreatedRevoker.revoke();
    m_disconnectedRevoker.revoke();

    if (m_player) {
        try {
            m_player.Source(nullptr);
            m_player.Close();
        } catch (const winrt::hresult_error& e) {
            fmt::print("[ShutdownMedia] player error: {}\n", winrt::to_string(e.message()));
        }
        m_player = nullptr;
    }

    if (m_session) {
        try {
            m_session.Close();
        } catch (const winrt::hresult_error& e) {
            fmt::print("[ShutdownMedia] session error: {}\n", winrt::to_string(e.message()));
        }
        m_session = nullptr;
    }
    m_connection = nullptr;
}

void MediaWorker::OnConnectionCreated(
    MiracastReceiverSession const& /*session*/,
    MiracastReceiverConnectionCreatedEventArgs const& args) {
    m_connection = args.Connection();
    auto transmitter = m_connection.Transmitter();
    fmt::print("[OnConnectionCreated] thread={}, from: {} ({})\n",
               GetCurrentThreadId(),
               winrt::to_string(transmitter.Name()),
               winrt::to_string(transmitter.MacAddress()));
}

void MediaWorker::OnMediaSourceCreated(
    MiracastReceiverSession const& /*session*/,
    MiracastReceiverMediaSourceCreatedEventArgs const& args) {
    fmt::print("[OnMediaSourceCreated] thread={}\n", GetCurrentThreadId());

    try {
        auto mediaSource = args.MediaSource();

        m_player = MediaPlayer();
        m_player.AutoPlay(true);
        // 实时播放：禁用 MediaPlayer 的预缓冲，显著降低 Miracast 延迟（否则会“卡”）
        m_player.RealTimePlayback(true);

        // 流建立后（MediaOpened）再建议视频设置：用异步接口（同步版会 E_FAIL），
        // 建议 1080p@20Mbps：4K 低码率反而更糊，1080p 高码率更清晰。
        // getOp/suggestOp 在 Completed 回调里按值捕获自身以保持存活。
        auto connection = args.Connection();
        MainWindow* uiMain = m_ui;
        m_player.MediaOpened(
            [uiMain, connection, compositor = m_compositor](wmp::MediaPlayer const& player,
                                 winrt::Windows::Foundation::IInspectable const&) {
                auto sess = player.PlaybackSession();
                fmt::print("[MediaOpened] thread={}, {}x{}\n",
                           GetCurrentThreadId(), sess.NaturalVideoWidth(), sess.NaturalVideoHeight());

                // 避免视频被放大模糊：窗口比视频大时收缩窗口
                int vw = sess.NaturalVideoWidth();
                int vh = sess.NaturalVideoHeight();
                QMetaObject::invokeMethod(uiMain, [uiMain, vw, vh]() {
                    if (uiMain) {
                        uiMain->fitVideo(vw, vh);
                    }
                }, Qt::QueuedConnection);

                try {
                    auto streamControl = connection.StreamControl();
                    auto getOp = streamControl.GetVideoStreamSettingsAsync();
                    getOp.Completed([streamControl, getOp](auto const&, auto const&) {
                        try {
                            auto settings = getOp.GetResults();
                            fmt::print("[MediaOpened] current video: {}x{} @{} bps\n",
                                       settings.Size().Width, settings.Size().Height, settings.Bitrate());
                            settings.Size({1920, 1080});
                            settings.Bitrate(20'000'000);  // 20 Mbps，网络弱可调低
                            auto suggestOp = streamControl.SuggestVideoStreamSettingsAsync(settings);
                            suggestOp.Completed([suggestOp](auto const&, auto const&) {
                                fmt::print("[MediaOpened] suggested 1920x1080 @20Mbps\n");
                            });
                        } catch (const winrt::hresult_error& e) {
                            fmt::print("[MediaOpened] video settings failed: {} (0x{:x})\n",
                                       winrt::to_string(e.message()), static_cast<unsigned>(e.code().value));
                        }
                    });
                } catch (const winrt::hresult_error& e) {
                    fmt::print("[MediaOpened] stream control failed: {} (0x{:x})\n",
                               winrt::to_string(e.message()), static_cast<unsigned>(e.code().value));
                }

                // 关键：GetSurface 默认生成 640x480 的 surface，不先 SetSurfaceSize 会放大模糊。
                // 视频已加载（MediaOpened），按视频原生分辨率设置 surface 尺寸再创建。
                try {
                    player.SetSurfaceSize({(float)vw, (float)vh});
                    auto mpSurface = player.GetSurface(compositor);
                    auto compSurface = mpSurface.CompositionSurface();
                    fmt::print("[MediaOpened] GetSurface OK, surface={}, size={}x{}\n",
                               compSurface ? "valid" : "null", vw, vh);
                    QMetaObject::invokeMethod(uiMain, [uiMain, surface = compSurface]() {
                        if (uiMain) {
                            uiMain->setVideoSurface(surface);
                        }
                    }, Qt::QueuedConnection);
                } catch (const winrt::hresult_error& e) {
                    fmt::print("[MediaOpened] GetSurface failed: {}\n", winrt::to_string(e.message()));
                }
            });

        m_player.MediaFailed(
            [](wmp::MediaPlayer const&,
               wmp::MediaPlayerFailedEventArgs const& e) {
                fmt::print("[MediaFailed] {}\n", winrt::to_string(e.ErrorMessage()));
            });

        m_player.Source(mediaSource);
        m_player.Play();
        fmt::print("[OnMediaSourceCreated] Play called\n");
    } catch (const winrt::hresult_error& e) {
        fmt::print("[OnMediaSourceCreated] error: {}\n", winrt::to_string(e.message()));
    }
}

void MediaWorker::OnDisconnected(
    MiracastReceiverSession const& /*session*/,
    MiracastReceiverDisconnectedEventArgs const& /*args*/) {
    fmt::print("[OnDisconnected] thread={}\n", GetCurrentThreadId());

    // 在本线程同步拆除播放器（泵仍在跑，安全），UI 线程只负责清空视觉
    if (m_player) {
        try {
            m_player.Source(nullptr);
            m_player.Close();
        } catch (const winrt::hresult_error& e) {
            fmt::print("[OnDisconnected] player error: {}\n", winrt::to_string(e.message()));
        }
        m_player = nullptr;
    }
    m_connection = nullptr;

    MainWindow* ui = m_ui;
    QMetaObject::invokeMethod(ui,
        [ui]() {
            if (ui) {
                ui->clearVideo();
            }
        },
        Qt::QueuedConnection);
}
