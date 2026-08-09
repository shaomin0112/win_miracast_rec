#include "main_window.h"
#include "media_worker.h"

#include <QCloseEvent>
#include <QGridLayout>
#include <QLayoutItem>
#include <QPalette>
#include <QShowEvent>

#include <fmt/format.h>

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("Miracast Receiver"));
    resize(1280, 720);

    auto* central = new QWidget(this);
    m_grid = new QGridLayout(central);
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setSpacing(2);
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

    m_compositionInitialized = true;
    fmt::print("[InitComposition] OK (per-slot targets created on connect)\n");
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

MainWindow::VideoSlot& MainWindow::ensureSlot(int slotId) {
    auto it = m_slots.find(slotId);
    if (it != m_slots.end()) {
        return it->second;
    }

    VideoSlot slot;
    // 父对象必须是网格所在的 central widget，避免 Qt 重贴父时重建原生 HWND（会失效 target）
    slot.widget = new QWidget(centralWidget());
    slot.widget->setAttribute(Qt::WA_NativeWindow);
    slot.widget->setAutoFillBackground(true);
    QPalette pal = slot.widget->palette();
    pal.setColor(QPalette::Window, Qt::black);
    slot.widget->setPalette(pal);

    // 在该控件的原生 HWND 上创建 DesktopWindowTarget
    auto interop = m_compositor.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();
    wucd::DesktopWindowTarget target{nullptr};
    HRESULT hr = interop->CreateDesktopWindowTarget(
        reinterpret_cast<HWND>(slot.widget->winId()), FALSE,
        reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(
            winrt::put_abi(target)));
    if (FAILED(hr)) {
        fmt::print("[MainWindow] slot {} CreateDesktopWindowTarget failed: 0x{:x}\n",
                   slotId, static_cast<unsigned>(hr));
    }
    slot.target = target;

    slot.root = m_compositor.CreateContainerVisual();
    slot.root.RelativeSizeAdjustment({1.0f, 1.0f});
    slot.target.Root(slot.root);

    m_slots.emplace(slotId, std::move(slot));
    relayoutSlots();
    fmt::print("[MainWindow] created video slot {}, active={}\n", slotId, m_slots.size());
    return m_slots[slotId];
}

void MainWindow::setVideoSurface(int slotId, wuc::ICompositionSurface const& surface) {
    fmt::print("[setVideoSurface] slot={}, thread={}\n", slotId, GetCurrentThreadId());
    if (!m_compositor) {
        return;
    }
    VideoSlot& slot = ensureSlot(slotId);

    auto brush = m_compositor.CreateSurfaceBrush(surface);
    brush.Stretch(wuc::CompositionStretch::Uniform);

    auto visual = m_compositor.CreateSpriteVisual();
    visual.Brush(brush);
    visual.RelativeSizeAdjustment({1.0f, 1.0f});

    slot.root.Children().RemoveAll();
    slot.root.Children().InsertAtTop(visual);
    slot.videoVisual = visual;
    fmt::print("[setVideoSurface] slot={} visual inserted\n", slotId);
}

void MainWindow::removeVideoSlot(int slotId) {
    fmt::print("[removeVideoSlot] slot={}, thread={}\n", slotId, GetCurrentThreadId());
    auto it = m_slots.find(slotId);
    if (it == m_slots.end()) {
        return;
    }
    if (it->second.widget) {
        it->second.widget->hide();       // 先隐藏，避免 deleteLater 前旧画面残留
        it->second.widget->deleteLater();
    }
    m_slots.erase(it);  // VideoSlot 析构释放 target/root/visual
    relayoutSlots();
    fmt::print("[removeVideoSlot] slot={} removed, active={}\n", slotId, m_slots.size());
}

void MainWindow::relayoutSlots() {
    // 清空网格（只删布局项，控件由 m_slots 管理）
    while (QLayoutItem* item = m_grid->takeAt(0)) {
        delete item;
    }

    // 重置所有行列伸缩：否则从多列/多行变单列/单行时，旧的伸缩仍占空间
    // （例如 2 分屏变 1 个时，列 1 的 stretch=1 残留会让剩下的只占左半边）
    for (int r = 0; r < 8; ++r) {
        m_grid->setRowStretch(r, 0);
    }
    for (int c = 0; c < 8; ++c) {
        m_grid->setColumnStretch(c, 0);
    }

    const int n = static_cast<int>(m_slots.size());
    const int cols = (n == 4) ? 2 : n;             // 1→1x1，2→1x2，3→1x3，4→2x2
    const int rows = (n == 0) ? 1 : (n + cols - 1) / cols;
    int row = 0, col = 0;
    for (auto& [id, slot] : m_slots) {
        m_grid->addWidget(slot.widget, row, col);
        if (++col >= cols) {
            col = 0;
            ++row;
        }
    }
    for (int r = 0; r < rows; ++r) {
        m_grid->setRowStretch(r, 1);
    }
    for (int c = 0; c < cols; ++c) {
        m_grid->setColumnStretch(c, 1);
    }
}

void MainWindow::requestShutdown() {
    close();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    stopReceiver();
    QMainWindow::closeEvent(event);
}
