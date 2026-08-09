#include "main_window.h"
#include "media_worker.h"

#include <QCloseEvent>
#include <QPalette>
#include <QShowEvent>
#include <QVBoxLayout>

#include <fmt/format.h>

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("Miracast Receiver"));
    resize(1280, 720);

    auto* central = new QWidget(this);
    m_videoSurface = new QWidget(central);
    m_videoSurface->setAttribute(Qt::WA_NativeWindow);
    m_videoSurface->setAutoFillBackground(true);
    QPalette pal = m_videoSurface->palette();
    pal.setColor(QPalette::Window, Qt::black);
    m_videoSurface->setPalette(pal);

    auto* layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_videoSurface);
    setCentralWidget(central);

    m_mediaWorker = std::make_unique<MediaWorker>();
}

MainWindow::~MainWindow() {
    stopReceiver();
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (!m_compositionInitialized) {
        InitComposition();
    }
}

bool MainWindow::InitComposition() {
    if (m_compositionInitialized) {
        return true;
    }

    DispatcherQueueOptions options{
        sizeof(DispatcherQueueOptions),
        DQTYPE_THREAD_CURRENT,
        DQTAT_COM_STA
    };
    HRESULT hr = CreateDispatcherQueueController(options, m_dqController.put());
    if (FAILED(hr)) {
        fmt::print("[InitComposition] CreateDispatcherQueueController failed: 0x{:x}\n", static_cast<unsigned>(hr));
        return false;
    }
    fmt::print("[InitComposition] DispatcherQueue OK\n");

    try {
        m_compositor = wuc::Compositor();
        fmt::print("[InitComposition] Compositor OK\n");
    } catch (const winrt::hresult_error& e) {
        fmt::print("[InitComposition] Compositor failed: {}\n", winrt::to_string(e.message()));
        return false;
    }

    auto interop = m_compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
    wucd::DesktopWindowTarget target{nullptr};
    hr = interop->CreateDesktopWindowTarget(
        reinterpret_cast<HWND>(m_videoSurface->winId()), FALSE,
        reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
            winrt::put_abi(target)));
    if (FAILED(hr)) {
        fmt::print("[InitComposition] CreateDesktopWindowTarget failed: 0x{:x}\n", static_cast<unsigned>(hr));
        return false;
    }
    fmt::print("[InitComposition] DesktopWindowTarget OK\n");

    m_target = target;

    m_rootVisual = m_compositor.CreateContainerVisual();
    m_rootVisual.RelativeSizeAdjustment({1.0f, 1.0f});
    m_target.Root(m_rootVisual);

    m_compositionInitialized = true;
    fmt::print("[InitComposition] OK\n");
    return true;
}

void MainWindow::startReceiver() {
    if (!m_compositionInitialized) {
        InitComposition();
    }
    if (!m_compositionInitialized) {
        fmt::print("[MainWindow] cannot start receiver: composition not initialized\n");
        return;
    }
    m_mediaWorker->Start(this, m_compositor);
}

void MainWindow::stopReceiver() {
    if (m_mediaStopped) {
        return;
    }
    m_mediaStopped = true;
    m_mediaWorker->Stop();
}

void MainWindow::setVideoSurface(wuc::ICompositionSurface const& surface) {
    fmt::print("[setVideoSurface] thread={}\n", GetCurrentThreadId());
    if (!m_compositor || !m_rootVisual) {
        return;
    }

    auto brush = m_compositor.CreateSurfaceBrush(surface);
    brush.Stretch(wuc::CompositionStretch::Uniform);

    auto visual = m_compositor.CreateSpriteVisual();
    visual.Brush(brush);
    visual.RelativeSizeAdjustment({1.0f, 1.0f});

    m_rootVisual.Children().RemoveAll();
    m_rootVisual.Children().InsertAtTop(visual);
    m_videoVisual = visual;
    fmt::print("[setVideoSurface] visual inserted\n");
}

void MainWindow::fitVideo(int videoWidth, int videoHeight) {
    const qreal dpr = devicePixelRatioF();
    const int physW = qRound(width() * dpr);
    const int physH = qRound(height() * dpr);
    fmt::print("[fitVideo] window(logical)={}x{}, physical={}x{}, dpr={:.2f}, video={}x{}\n",
               width(), height(), physW, physH, dpr, videoWidth, videoHeight);
    if (videoWidth <= 0 || videoHeight <= 0 || isMaximized()) {
        return;
    }

    // 视频被放大才会模糊：物理窗口比视频大时，把物理窗口缩到不超过视频原生尺寸。
    // 高 DPI 下逻辑窗口小但物理像素多，必须按物理尺寸比较。
    if (physW > videoWidth || physH > videoHeight) {
        QSize targetPhys(videoWidth, videoHeight);
        targetPhys.scale(QSize(physW, physH), Qt::KeepAspectRatio);  // 不超过当前物理尺寸
        QSize targetLog(qRound(targetPhys.width() / dpr), qRound(targetPhys.height() / dpr));
        if (targetLog != size()) {
            resize(targetLog);
            fmt::print("[fitVideo] resized to {}x{} (logical), physical {}x{}\n",
                       targetLog.width(), targetLog.height(),
                       qRound(targetLog.width() * dpr), qRound(targetLog.height() * dpr));
        }
    }
}

void MainWindow::clearVideo() {
    fmt::print("[clearVideo] thread={}\n", GetCurrentThreadId());
    if (m_rootVisual) {
        m_rootVisual.Children().RemoveAll();
    }
    m_videoVisual = nullptr;
}

void MainWindow::requestShutdown() {
    close();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    stopReceiver();
    QMainWindow::closeEvent(event);
}
