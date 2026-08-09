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

        // 多源：最多 4 个 Source 同时投屏；满员时新源接管最旧的连接
        self->m_session.MaxSimultaneousConnections(4);
        self->m_session.AllowConnectionTakeover(true);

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

    // 拆除所有源的播放器
    for (auto& [id, player] : m_players) {
        try {
            player.Source(nullptr);
            player.Close();
        } catch (const winrt::hresult_error& e) {
            fmt::print("[ShutdownMedia] player {} error: {}\n", id, winrt::to_string(e.message()));
        }
    }
    m_players.clear();
    m_connections.clear();

    if (m_session) {
        try {
            m_session.Close();
        } catch (const winrt::hresult_error& e) {
            fmt::print("[ShutdownMedia] session error: {}\n", winrt::to_string(e.message()));
        }
        m_session = nullptr;
    }
}

int MediaWorker::findSlotId(wm::MiracastReceiverConnection const& conn) const {
    for (auto const& [id, c] : m_connections) {
        if (c == conn) {
            return id;
        }
    }
    return -1;
}

void MediaWorker::OnConnectionCreated(
    MiracastReceiverSession const& /*session*/,
    MiracastReceiverConnectionCreatedEventArgs const& args) {
    auto conn = args.Connection();
    int id = m_nextSlotId++;
    m_connections.emplace(id, conn);  // MiracastReceiverConnection 无默认构造，须 emplace
    auto transmitter = conn.Transmitter();
    fmt::print("[OnConnectionCreated] slot={}, thread={}, from: {} ({})\n",
               id, GetCurrentThreadId(),
               winrt::to_string(transmitter.Name()),
               winrt::to_string(transmitter.MacAddress()));
}

void MediaWorker::OnMediaSourceCreated(
    MiracastReceiverSession const& /*session*/,
    MiracastReceiverMediaSourceCreatedEventArgs const& args) {
    int id = findSlotId(args.Connection());
    fmt::print("[OnMediaSourceCreated] slot={}, thread={}\n", id, GetCurrentThreadId());
    if (id < 0) {
        return;
    }

    try {
        auto mediaSource = args.MediaSource();
        auto connection = args.Connection();
        MainWindow* uiMain = m_ui;

        // 用 MediaPlaybackItem 包裹，便于后续按需操作音视频轨道（如禁用音频降延迟）。
        winrt::Windows::Media::Playback::MediaPlaybackItem playbackItem(mediaSource);

        auto& player = m_players[id];
        player = MediaPlayer();
        player.AutoPlay(true);
        // 实时播放：禁用 MediaPlayer 的预缓冲，显著降低 Miracast 延迟（否则会“卡”）
        player.RealTimePlayback(true);
        // 【延迟优化】用实时音效音频类别，减小音频输出缓冲，降低音视频同步对视频的拖慢。
        player.AudioCategory(wmp::MediaPlayerAudioCategory::GameEffects);

        player.MediaOpened(
            [uiMain, id, connection, compositor = m_compositor](wmp::MediaPlayer const& p,
                 winrt::Windows::Foundation::IInspectable const&) {
                auto sess = p.PlaybackSession();
                int vw = sess.NaturalVideoWidth();
                int vh = sess.NaturalVideoHeight();
                fmt::print("[MediaOpened] slot={}, thread={}, {}x{}\n", id, GetCurrentThreadId(), vw, vh);

                // 先挂视频：GetSurface 默认 640x480，不 SetSurfaceSize 会放大模糊。
                try {
                    p.SetSurfaceSize({(float)vw, (float)vh});
                    auto mpSurface = p.GetSurface(compositor);
                    auto compSurface = mpSurface.CompositionSurface();
                    fmt::print("[MediaOpened] slot={}, GetSurface OK, size={}x{}\n", id, vw, vh);
                    QMetaObject::invokeMethod(uiMain, [uiMain, id, surface = compSurface]() {
                        if (uiMain) {
                            uiMain->setVideoSurface(id, surface);
                        }
                    }, Qt::QueuedConnection);
                } catch (const winrt::hresult_error& e) {
                    fmt::print("[MediaOpened] slot={} GetSurface failed: {}\n", id, winrt::to_string(e.message()));
                }

                // 缓冲诊断（仅日志，异常不影响画面）
                try {
                    fmt::print("[MediaOpened] slot={} buffering: {:.0f}%\n", id, sess.BufferingProgress() * 100.0);
                } catch (const winrt::hresult_error&) {
                    fmt::print("[MediaOpened] slot={} buffering: n/a\n", id);
                }

                // 码率建议（异步）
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
            });

        player.MediaFailed(
            [id](wmp::MediaPlayer const&, wmp::MediaPlayerFailedEventArgs const& e) {
                fmt::print("[MediaFailed] slot={}: {}\n", id, winrt::to_string(e.ErrorMessage()));
            });

        player.Source(playbackItem);
        player.Play();
        fmt::print("[OnMediaSourceCreated] slot={} Play called\n", id);
    } catch (const winrt::hresult_error& e) {
        fmt::print("[OnMediaSourceCreated] slot={} error: {}\n", id, winrt::to_string(e.message()));
    }
}

void MediaWorker::OnDisconnected(
    MiracastReceiverSession const& /*session*/,
    MiracastReceiverDisconnectedEventArgs const& args) {
    int id = findSlotId(args.Connection());
    fmt::print("[OnDisconnected] slot={}, thread={}\n", id, GetCurrentThreadId());

    // 在本线程同步拆除该 slot 的播放器（泵仍在跑，安全）
    if (id >= 0) {
        auto it = m_players.find(id);
        if (it != m_players.end()) {
            try {
                it->second.Source(nullptr);
                it->second.Close();
            } catch (const winrt::hresult_error& e) {
                fmt::print("[OnDisconnected] slot={} player error: {}\n", id, winrt::to_string(e.message()));
            }
            m_players.erase(it);
        }
        m_connections.erase(id);
    }

    MainWindow* ui = m_ui;
    QMetaObject::invokeMethod(ui,
        [ui, id]() {
            if (ui) {
                ui->removeVideoSlot(id);
            }
        },
        Qt::QueuedConnection);
}
