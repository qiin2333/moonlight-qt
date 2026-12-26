#import <AppKit/AppKit.h>

#include "macstreamoverlays.h"

#include <QPlatformSurfaceEvent>
#include <utility>

void MacStreamOverlays::detach(Overlay& overlay, NSWindow* stream)
{
    if (overlay.native == nil) {
        return;
    }

    if (overlay.native.parentWindow == stream) {
        [stream removeChildWindow:overlay.native];
    }
    overlay.native.collectionBehavior = overlay.originalBehavior;
    overlay.native.level = overlay.originalLevel;
    if (overlay.originalParent && !overlay.native.parentWindow) {
        [overlay.originalParent addChildWindow:overlay.native ordered:NSWindowAbove];
    }
    [overlay.originalParent release];
    [overlay.native release];
    overlay.originalParent = nil;
    overlay.native = nil;
}

void MacStreamOverlays::attach(Overlay& overlay)
{
    if (!m_Stream || !overlay.window || !overlay.window->handle()) {
        return;
    }

    NSView* view = reinterpret_cast<NSView*>(overlay.window->winId());
    NSWindow* native = view.window;
    if (!native) {
        return;
    }
    if (overlay.native != native) {
        detach(overlay, m_Stream);
        overlay.native = [native retain];
        overlay.originalParent = [native.parentWindow retain];
        overlay.originalLevel = native.level;
        overlay.originalBehavior = native.collectionBehavior;
    }

    // Qt tools normally float independently. Keep them with the stream's
    // Space and let child ordering place them immediately above its video.
    const NSWindowCollectionBehavior behavior =
        (overlay.originalBehavior & ~(NSWindowCollectionBehaviorCanJoinAllSpaces |
                                      NSWindowCollectionBehaviorMoveToActiveSpace |
                                      NSWindowCollectionBehaviorFullScreenPrimary |
                                      NSWindowCollectionBehaviorFullScreenNone)) |
        NSWindowCollectionBehaviorFullScreenAuxiliary;
    if (native.collectionBehavior != behavior) {
        native.collectionBehavior = behavior;
    }
    if (native.parentWindow != m_Stream) {
        [native.parentWindow removeChildWindow:native];
        [m_Stream addChildWindow:native ordered:NSWindowAbove];
    }
    if (native.level != m_Stream.level) {
        native.level = m_Stream.level;
    }
}

bool MacStreamOverlays::eventFilter(QObject* object, QEvent* event)
{
    for (Overlay& overlay : m_Overlays) {
        if (overlay.window != object) {
            continue;
        }
        if (event->type() == QEvent::Hide ||
            (event->type() == QEvent::PlatformSurface &&
             static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() ==
                 QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)) {
            detach(overlay, m_Stream);
        } else if (event->type() == QEvent::Show ||
                   (event->type() == QEvent::Expose && overlay.window->isVisible())) {
            attach(overlay);
        }
        break;
    }
    return false;
}

MacStreamOverlays::~MacStreamOverlays()
{
    setStreamWindow(nil);
}

void MacStreamOverlays::setOverlayWindows(QWindow* button, QWindow* panel, QWindow* toast,
                                          QWindow* stats)
{
    const std::array<QWindow*, 4> windows = { button, panel, toast, stats };
    for (size_t i = 0; i < windows.size(); ++i) {
        auto& overlay = m_Overlays[i];
        if (overlay.window == windows[i]) {
            continue;
        }
        detach(overlay, m_Stream);
        if (overlay.window) {
            overlay.window->removeEventFilter(this);
        }
        overlay.window = windows[i];
        if (overlay.window) {
            overlay.window->installEventFilter(this);
            if (overlay.window->isVisible()) {
                attach(overlay);
            }
        }
    }
}

void MacStreamOverlays::setStreamWindow(NSWindow* window)
{
    if (m_Stream == window) {
        return;
    }
    NSWindow* previousStream = std::exchange(m_Stream, window);
    for (auto& overlay : m_Overlays) {
        detach(overlay, previousStream);
        if (window && overlay.window && overlay.window->isVisible()) {
            attach(overlay);
        }
    }
}
