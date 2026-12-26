#include "macnotchspace.h"
#include "macstreamoverlays.h"
#include "streamutils.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>

#include <SDL.h>
#include <SDL_syswm.h>

namespace {

CGDirectDisplayID displayId(NSScreen* screen)
{
    return [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
}

bool wantsFullNotchedScreen(NSScreen* screen, int width, int height)
{
    const auto id = displayId(screen);
    if (!id || !CGDisplayIsBuiltin(id) || CGDisplayIsInMirrorSet(id)) {
        return false;
    }
    if (@available(macOS 12.0, *)) {
        // AppKit reports the inset in points. Match the same native pixel
        // resolution offered by SystemProperties, including in scaled modes.
        return screen.safeAreaInsets.top > 0 &&
               StreamUtils::getMacNativeDisplaySize(id) == QSize(width, height);
    }
    return false;
}

enum class SpacePhase
{
    Entering,
    Active,
    Exiting,
    Closed
};

} // namespace

@interface MLNotchSpaceController : NSObject <NSWindowDelegate> {
    SDL_Window* _sdlWindow;
    NSWindow* _stream;
    NSWindow* _carrier;
    CGDirectDisplayID _displayId;
    NSRect _originalFrame;
    NSWindowCollectionBehavior _originalBehavior;
    NSWindowLevel _originalLevel;
    Uint32 _originalFlags;
    SpacePhase _phase;
    BOOL _attached;
    BOOL _fallback;
    MacStreamOverlays _overlays;
}
- (instancetype)initWithStream:(NSWindow*)stream sdlWindow:(SDL_Window*)window;
- (void)start;
- (void)invalidate;
- (BOOL)isActive;
- (void)setButton:(QWindow*)button
            panel:(QWindow*)panel
            toast:(QWindow*)toast
            stats:(QWindow*)stats;
@end

@implementation MLNotchSpaceController

- (instancetype)initWithStream:(NSWindow*)stream sdlWindow:(SDL_Window*)window
{
    if ((self = [super init])) {
        _stream = [stream retain];
        _sdlWindow = window;
        _displayId = displayId(stream.screen);
        _originalFrame = stream.frame;
        _originalBehavior = stream.collectionBehavior;
        _originalLevel = stream.level;
        _originalFlags = SDL_GetWindowFlags(window);
        _phase = SpacePhase::Entering;

        _carrier = [[NSWindow alloc]
            initWithContentRect:_originalFrame
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        if (!_carrier) {
            [self release];
            return nil;
        }
        _carrier.releasedWhenClosed = NO;
        _carrier.excludedFromWindowsMenu = YES;
        _carrier.title = stream.title;
        _carrier.backgroundColor = NSColor.blackColor;
        _carrier.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
        [_carrier setFrame:_originalFrame display:NO];
        _carrier.delegate = self;
    }
    return self;
}

- (void)start
{
    // AppKit cannot reverse a Space transition while it is entering. Keep the
    // delegate alive through the eventual exit even if SDL tears down meanwhile.
    [self retain];
    [_carrier makeKeyAndOrderFront:nil];
    [_carrier toggleFullScreen:nil];
}

- (BOOL)isActive
{
    // Until SDL takes over a failed native transition, the fullscreen request
    // can still be canceled by the user.
    return _sdlWindow && (_phase == SpacePhase::Entering || _phase == SpacePhase::Active ||
                          (_phase == SpacePhase::Exiting && _fallback));
}

- (void)setButton:(QWindow*)button panel:(QWindow*)panel toast:(QWindow*)toast stats:(QWindow*)stats
{
    if (_sdlWindow) {
        _overlays.setOverlayWindows(button, panel, toast, stats);
    }
}

- (void)forgetStream
{
    _overlays.setOverlayWindows(nullptr, nullptr, nullptr, nullptr);
    _sdlWindow = nullptr;
    [_stream release];
    _stream = nil;
}

- (void)restoreStream
{
    if (!_attached) {
        return;
    }
    _attached = NO;
    _overlays.setStreamWindow(nil);
    [_carrier removeChildWindow:_stream];
    _stream.level = _originalLevel;
    SDL_SetWindowResizable(_sdlWindow,
                           (_originalFlags & SDL_WINDOW_RESIZABLE) ? SDL_TRUE : SDL_FALSE);
    SDL_SetWindowBordered(_sdlWindow,
                          (_originalFlags & SDL_WINDOW_BORDERLESS) ? SDL_FALSE : SDL_TRUE);
    _stream.collectionBehavior = _originalBehavior;
    [_stream setFrame:_originalFrame display:YES];
}

- (void)finish
{
    if (_phase == SpacePhase::Closed) {
        return;
    }
    _phase = SpacePhase::Closed;
    [self restoreStream];
    _carrier.delegate = nil;
    [_carrier close];
    if (_fallback && _sdlWindow) {
        SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO,
                    "Could not cover the notched display in its Space; using SDL fullscreen");
        if (SDL_SetWindowFullscreen(_sdlWindow, SDL_WINDOW_FULLSCREEN_DESKTOP) == 0) {
            SDL_RaiseWindow(_sdlWindow);
        } else {
            SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "SDL fullscreen fallback failed: %s",
                        SDL_GetError());
        }
    }
    [self forgetStream];
    [_carrier autorelease];
    _carrier = nil;
    [self autorelease]; // Balances start's retain after AppKit returns from the delegate.
}

- (void)leaveSpace
{
    _phase = SpacePhase::Exiting;
    [self restoreStream];
    [_carrier toggleFullScreen:nil];
}

- (void)invalidate
{
    _fallback = NO;
    if (_phase == SpacePhase::Active) {
        [self leaveSpace];
    } else {
        [self restoreStream];
    }
    [self forgetStream];
    // When entering, didEnter will exit without attaching the released window.
}

- (void)windowDidEnterFullScreen:(NSNotification*)notification
{
    (void)notification;
    if (_phase != SpacePhase::Entering) {
        return;
    }
    NSScreen* screen = _carrier.screen;
    if (!_sdlWindow || displayId(screen) != _displayId || CGDisplayIsInMirrorSet(_displayId)) {
        _fallback = _sdlWindow != nullptr;
        [self leaveSpace];
        return;
    }

    // Keep SDL's original NSWindow, responder chain and delegate. Cocoa SDL
    // derives absolute mouse coordinates and drawable sizes from this window.
    // Its style setters also preserve SDL's event listener through the change.
    SDL_SetWindowResizable(_sdlWindow, SDL_FALSE);
    SDL_SetWindowBordered(_sdlWindow, SDL_FALSE);
    _stream.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary;
    [_carrier addChildWindow:_stream ordered:NSWindowAbove];
    _attached = YES;
    _stream.level = NSPopUpMenuWindowLevel;
    if (![self coverScreen:screen]) {
        _fallback = YES;
        [self leaveSpace];
        return;
    }
    [_stream makeKeyAndOrderFront:nil];
    _overlays.setStreamWindow(_stream);
    _phase = SpacePhase::Active;
    SDL_LogInfo(SDL_LOG_CATEGORY_VIDEO,
                "Entered a native fullscreen Space with full notched display coverage");
}

- (BOOL)coverScreen:(NSScreen*)screen
{
    // AppKit may constrain the frame while changing its style or Space.
    const NSRect frame = screen.frame;
    if (!NSEqualRects(_stream.frame, frame)) {
        [_stream setFrame:frame display:YES];
    }
    return NSEqualRects(_stream.frame, frame);
}

- (void)windowDidChangeScreen:(NSNotification*)notification
{
    (void)notification;
    if (_phase != SpacePhase::Active || !_carrier.screen) {
        return;
    }
    NSScreen* screen = _carrier.screen;
    if (displayId(screen) != _displayId || CGDisplayIsInMirrorSet(_displayId) ||
        ![self coverScreen:screen]) {
        _fallback = YES;
        [self leaveSpace];
    }
}

- (void)windowWillExitFullScreen:(NSNotification*)notification
{
    (void)notification;
    if (_phase != SpacePhase::Closed) {
        _phase = SpacePhase::Exiting;
        [self restoreStream];
    }
}

- (void)windowDidExitFullScreen:(NSNotification*)notification
{
    (void)notification;
    [self finish];
}

- (void)windowDidFailToEnterFullScreen:(NSWindow*)window
{
    (void)window;
    _fallback = YES;
    [self finish];
}

- (void)windowDidFailToExitFullScreen:(NSWindow*)window
{
    (void)window;
    [self finish];
}

- (void)dealloc
{
    [_stream release];
    [_carrier release];
    [super dealloc];
}
@end

std::unique_ptr<MacNotchSpace> MacNotchSpace::enter(SDL_Window* window, int streamWidth,
                                                    int streamHeight)
{
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (![NSThread isMainThread] || !window || !SDL_GetWindowWMInfo(window, &info) ||
        info.subsystem != SDL_SYSWM_COCOA) {
        return nullptr;
    }
    NSWindow* stream = info.info.cocoa.window;
    if (!stream || stream.parentWindow || (stream.styleMask & NSWindowStyleMaskFullScreen) ||
        !wantsFullNotchedScreen(stream.screen, streamWidth, streamHeight)) {
        return nullptr;
    }

    MLNotchSpaceController* controller = [[MLNotchSpaceController alloc] initWithStream:stream
                                                                              sdlWindow:window];
    if (!controller) {
        return nullptr;
    }
    [controller start];
    return std::unique_ptr<MacNotchSpace>(new MacNotchSpace(controller));
}

MacNotchSpace::~MacNotchSpace()
{
    [m_Controller invalidate];
    [m_Controller release];
}

bool MacNotchSpace::isActive() const
{
    return [m_Controller isActive];
}

void MacNotchSpace::setOverlayWindows(QWindow* button, QWindow* panel, QWindow* toast,
                                      QWindow* stats)
{
    [m_Controller setButton:button panel:panel toast:toast stats:stats];
}
