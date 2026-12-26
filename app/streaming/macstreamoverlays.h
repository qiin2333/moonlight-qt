#pragma once

#include <QPointer>
#include <QWindow>
#include <array>

Q_FORWARD_DECLARE_OBJC_CLASS(NSWindow);

// Used by the AppKit Space controller on the GUI thread.
class MacStreamOverlays final : public QObject
{
public:
    ~MacStreamOverlays() override;
    void setOverlayWindows(QWindow* button, QWindow* panel, QWindow* toast, QWindow* stats);
    void setStreamWindow(NSWindow* window);

private:
    struct Overlay
    {
        QPointer<QWindow> window;
        NSWindow* native = nullptr;
        NSWindow* originalParent = nullptr;
        qintptr originalLevel = 0;
        quintptr originalBehavior = 0;
    };

    void attach(Overlay& overlay);
    static void detach(Overlay& overlay, NSWindow* stream);
    bool eventFilter(QObject* object, QEvent* event) override;

    std::array<Overlay, 4> m_Overlays;
    NSWindow* m_Stream = nullptr;
};
