#pragma once

#include "SDL_compat.h"
#include <QSize>
#include <QtGlobal>
#ifdef Q_OS_DARWIN
#include <CoreGraphics/CGDirectDisplay.h>
#endif

class QScreen;

class StreamUtils
{
public:
    struct DisplayMode
    {
        QSize resolution;
        QSize safeArea;
        int fps = 0;
    };

    // Read on the Qt GUI thread. An unavailable mode has empty dimensions or zero FPS.
    static DisplayMode displayModeForScreen(QScreen* screen);

    static
    Uint32 getPlatformWindowFlags();

    static
    SDL_Window* createTestWindow();

    static
    void scaleSourceToDestinationSurface(SDL_Rect* src, SDL_Rect* dst);

    static
    void screenSpaceToNormalizedDeviceCoords(SDL_FRect* rect, int viewportWidth, int viewportHeight);

    static
    void screenSpaceToNormalizedDeviceCoords(SDL_Rect* src, SDL_FRect* dst, int viewportWidth, int viewportHeight);

    static
    bool getNativeDesktopMode(int displayIndex, SDL_DisplayMode* mode, SDL_Rect* safeArea);

#ifdef Q_OS_DARWIN
    static QSize getMacNativeDisplaySize(CGDirectDisplayID displayId, SDL_Rect* safeArea = nullptr);
#endif

    static
    int getDisplayRefreshRate(SDL_Window* window);

    static
    bool hasFastAes();

    static
    int getDrmFdForWindow(SDL_Window* window, bool* needsClose);

    static
    int getDrmFd(bool preferRenderNode);

    static
    void enterAsyncLoggingMode();

    static
    void exitAsyncLoggingMode();
};
