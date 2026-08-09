#pragma once

#include <windows.h>
#include <windows.ui.composition.interop.h>
#include <DispatcherQueue.h>

#include <map>
#include <memory>

#include <QMainWindow>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>

namespace wuc = winrt::Windows::UI::Composition;
namespace wucd = winrt::Windows::UI::Composition::Desktop;

class MediaWorker;
class QGridLayout;

// 主窗口：只负责 Qt UI 线程上的窗口与 Composition 渲染。
// 支持多个 Source 同时投屏，每个源占一个网格单元（独立 DesktopWindowTarget）。
// 绝不调用 Miracast / MediaPlayer 的任何 API —— 那些都在媒体线程（MediaWorker）。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // 初始化 Composition（DispatcherQueue + Compositor）。幂等。
    bool InitComposition();

    void startReceiver();
    void stopReceiver();

    // 由媒体线程经 Qt 队列投递调用，运行在 UI 线程。
    // slotId 由媒体线程分配（连接 ID），setVideoSurface 内部会按需创建该槽位。
    void setVideoSurface(int slotId, wuc::ICompositionSurface const& surface);
    void removeVideoSlot(int slotId);

public slots:
    void requestShutdown();

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    struct VideoSlot {
        QWidget* widget{nullptr};          // 黑底子控件（WA_NativeWindow）
        wucd::DesktopWindowTarget target{nullptr};
        wuc::ContainerVisual root{nullptr};
        wuc::SpriteVisual videoVisual{nullptr};
    };

    VideoSlot& ensureSlot(int slotId);     // 槽位不存在则创建（控件 + target + root）
    void relayoutSlots();                  // 把现有槽位重排成等分网格

    winrt::com_ptr<ABI::Windows::System::IDispatcherQueueController> m_dqController;
    wuc::Compositor m_compositor{nullptr};
    QGridLayout* m_grid{nullptr};

    std::map<int, VideoSlot> m_slots;
    std::unique_ptr<MediaWorker> m_mediaWorker;

    bool m_compositionInitialized{false};
    bool m_mediaStopped{false};
};
