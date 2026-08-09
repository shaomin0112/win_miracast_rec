#pragma once

#include <windows.h>
#include <windows.ui.composition.interop.h>
#include <DispatcherQueue.h>

#include <memory>

#include <QMainWindow>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>

namespace wuc = winrt::Windows::UI::Composition;
namespace wucd = winrt::Windows::UI::Composition::Desktop;

class MediaWorker;

// 主窗口：只负责 Qt UI 线程上的窗口与 Composition 渲染。
// 绝不调用 Miracast / MediaPlayer 的任何 API —— 那些都在媒体线程（MediaWorker）。
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // 初始化 Composition（DispatcherQueue + Compositor + DesktopWindowTarget）。
    // 幂等；showEvent 与 startReceiver 都可能触发。
    bool InitComposition();

    void startReceiver();
    void stopReceiver();

    // 由媒体线程经 Qt 队列投递调用，运行在 UI 线程。
    void setVideoSurface(wuc::ICompositionSurface const& surface);
    void clearVideo();

    // 自动调整窗口：当窗口比视频大（视频被放大）时，收缩窗口到不超过视频原生尺寸。
    void fitVideo(int videoWidth, int videoHeight);

public slots:
    void requestShutdown();

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    winrt::com_ptr<ABI::Windows::System::IDispatcherQueueController> m_dqController;
    wuc::Compositor m_compositor{nullptr};
    wucd::DesktopWindowTarget m_target{nullptr};
    wuc::ContainerVisual m_rootVisual{nullptr};
    wuc::SpriteVisual m_videoVisual{nullptr};

    QWidget* m_videoSurface{nullptr};
    std::unique_ptr<MediaWorker> m_mediaWorker;

    bool m_compositionInitialized{false};
    bool m_mediaStopped{false};
};
