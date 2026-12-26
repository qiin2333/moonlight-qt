#pragma once

#include <memory>

#ifdef __OBJC__
@class MLNotchSpaceController;
#else
class MLNotchSpaceController;
#endif
struct SDL_Window;
class QWindow;

// Use on the AppKit main thread. Destroy the Space before destroying its SDL window.
class MacNotchSpace
{
public:
    static std::unique_ptr<MacNotchSpace> enter(SDL_Window* window, int streamWidth,
                                                int streamHeight);
    ~MacNotchSpace();

    MacNotchSpace(const MacNotchSpace&) = delete;
    MacNotchSpace& operator=(const MacNotchSpace&) = delete;

    bool isActive() const;
    void setOverlayWindows(QWindow* button, QWindow* panel, QWindow* toast, QWindow* stats);

private:
    explicit MacNotchSpace(MLNotchSpaceController* controller) : m_Controller(controller) {}
    MLNotchSpaceController* m_Controller;
};
