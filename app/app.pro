QT += core concurrent quick network quickcontrols2 svg widgets gui-private
!config_SL: QT += multimedia
# Linux StatusNotifier requires a registered host, not just its watcher.
# Keep builds without Qt D-Bus (e.g. embedded targets) supported.
linux:!config_SL:!embedded:qtHaveModule(dbus): QT += dbus
CONFIG += c++17

unix:!macx {
    TARGET = moonlight
} else {
    # On macOS, this is the name displayed in the global menu bar
    TARGET = Moonlight
}

include(../globaldefs.pri)

win32 {
    VERSION_PYTHON = python
} else {
    VERSION_PYTHON = python3
}

VERSION_SCRIPT = $$shell_quote($$PWD/../scripts/derive-version.py)
VERSION_SOURCE_ROOT = $$shell_quote($$PWD/..)
MOONLIGHT_VERSION = $$system($$VERSION_PYTHON $$VERSION_SCRIPT --source-root $$VERSION_SOURCE_ROOT --field display)
MOONLIGHT_NUMERIC_VERSION = $$system($$VERSION_PYTHON $$VERSION_SCRIPT --source-root $$VERSION_SOURCE_ROOT --field numeric)

isEmpty(MOONLIGHT_VERSION): MOONLIGHT_VERSION = $$cat(version.txt)
isEmpty(MOONLIGHT_NUMERIC_VERSION): MOONLIGHT_NUMERIC_VERSION = $$cat(version.txt)

build_version_header.input = $$PWD/buildversion.h.in
build_version_header.output = $$OUT_PWD/generated/buildversion.h
QMAKE_SUBSTITUTES += build_version_header
INCLUDEPATH += $$OUT_PWD/generated

# Precompile QML files to avoid writing qmlcache on portable versions.
# Since this binds the app against the Qt runtime version, we will only
# do this for Windows and Mac (when disable-prebuilts is not defined),
# since they always ship with the matching build of the Qt runtime.
!disable-prebuilts {
    win32|macx {
        CONFIG(release, debug|release) {
            CONFIG += qtquickcompiler
        }
    }
}

TEMPLATE = app

include(../file-mapping/file-mapping.pri)

# The following define makes your compiler emit warnings if you use
# any feature of Qt which has been marked as deprecated (the exact warnings
# depend on your compiler). Please consult the documentation of the
# deprecated API in order to know how to port your code away from it.
DEFINES += QT_DEPRECATED_WARNINGS

# You can also make your code fail to compile if you use deprecated APIs.
# In order to do so, uncomment the following line.
# You can also select to disable deprecated APIs only up to a certain version of Qt.
DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

win32 {
    !exists($$PWD/../libs/windows) {
        error("Missing dependencies. Please run 'powershell .\setup-deps.ps1' to fetch prebuilt libraries.")
    }

    contains(QT_ARCH, x86_64) {
        LIBS += -L$$PWD/../libs/windows/lib/x64
        INCLUDEPATH += $$PWD/../libs/windows/include/x64 $$PWD/../libs/windows/include/x64/SDL2
    }
    contains(QT_ARCH, arm64) {
        LIBS += -L$$PWD/../libs/windows/lib/arm64
        INCLUDEPATH += $$PWD/../libs/windows/include/arm64 $$PWD/../libs/windows/include/arm64/SDL2
    }

    INCLUDEPATH += $$PWD/../libs/windows/include
    LIBS += ws2_32.lib winmm.lib dxva2.lib ole32.lib uuid.lib gdi32.lib user32.lib d3d9.lib dwmapi.lib dbghelp.lib advapi32.lib
}
macx:!disable-prebuilts {
    !exists($$PWD/../libs/mac) {
        error("Missing dependencies. Please run 'python3 setup-deps.py' to fetch prebuilt libraries.")
    }

    INCLUDEPATH += $$PWD/../libs/mac/include $$PWD/../libs/mac/include/SDL2
    LIBS += -L$$PWD/../libs/mac/lib
}

unix:if(!macx|disable-prebuilts) {
    CONFIG += link_pkgconfig
    PKGCONFIG += openssl sdl2 SDL2_ttf

    # We have our own optimized libopus.a for Steam Link
    if(!config_SL|disable-prebuilts) {
        PKGCONFIG += opus
    }

    # Desktop overlay event monitors are independent of the video decoder.
    # Keep these checks outside !disable-ffmpeg so software-only builds can
    # still avoid polling Qt while the floating button is idle.
    linux:!config_SL {
        !disable-x11:packagesExist(xcb) {
            DEFINES += HAVE_XCB_DISPLAY_MONITOR
            PKGCONFIG += xcb
        }
    }

    !disable-ffmpeg {
        packagesExist(libavcodec) {
            PKGCONFIG += libavcodec libavutil libswscale
            CONFIG += ffmpeg

            !disable-pyrowave:packagesExist(pyrowave-shared) {
                CONFIG += pyrowave
            }

            !disable-libva {
                packagesExist(libva) {
                    !disable-x11 {
                        packagesExist(libva-x11) {
                            CONFIG += libva-x11
                        }
                    }
                    !disable-wayland {
                        packagesExist(libva-wayland) {
                            CONFIG += libva-wayland
                        }
                    }
                    !disable-libdrm {
                        packagesExist(libva-drm) {
                            CONFIG += libva-drm
                        }
                    }
                    CONFIG += libva
                }
            }

            !disable-libvdpau {
                packagesExist(vdpau) {
                    CONFIG += libvdpau
                }
            }

            !disable-mmal {
                packagesExist(mmal) {
                    PKGCONFIG += mmal
                    CONFIG += mmal
                }
            }

            !disable-libdrm {
                packagesExist(libdrm) {
                    PKGCONFIG += libdrm
                    CONFIG += libdrm
                }
            }

            # Disabled by default due to reliability issues. See #1314.
            # CUDA interop is superseded by VDPAU and Vulkan Video.
            enable-cuda {
                packagesExist(ffnvcodec) {
                    PKGCONFIG += ffnvcodec
                    CONFIG += cuda
                }
            }

            !disable-libplacebo {
                packagesExist(libplacebo) {
                    PKGCONFIG += libplacebo
                    CONFIG += libplacebo
                }
            }
        }

        !disable-wayland {
            packagesExist(wayland-client) {
                CONFIG += wayland
                PKGCONFIG += wayland-client
            }
        }

        !disable-x11 {
            packagesExist(x11) {
                DEFINES += HAS_X11
                PKGCONFIG += x11
            }
        }
    }
}
win32 {
    LIBS += -llibssl -llibcrypto -lSDL2 -lSDL2_ttf -lavcodec -lavutil -lswscale -lopus -ldxgi -ld3d11 -llibplacebo
    CONFIG += ffmpeg libplacebo
    !disable-pyrowave:config_pyrowave: CONFIG += pyrowave
}
win32:!winrt:contains(QT_ARCH, x86_64): CONFIG += easytier
macx: CONFIG += easytier
easytier {
    DEFINES += HAVE_EASYTIER
    win32: LIBS += -lcrypt32
    macx {
        LIBS += -framework Security
        SOURCES += backend/easytierkeychain.mm
    }
    SOURCES += backend/easytier.cpp backend/easytierruntime.cpp backend/easytierprotocol.cpp backend/remoteinvitation.cpp
    HEADERS += backend/easytier.h backend/easytierprotocol.h backend/remoteinvitation.h
}
win32:!winrt {
    DEFINES += HAVE_WINDOWS_RAW_TOUCHPAD HAVE_WINDOWS_PEN_INPUT HAVE_PHYSICAL_DS5_HAPTICS
    LIBS += -lhid -lsetupapi
    SOURCES += \
        streaming/input/wintouchpad.cpp \
        streaming/input/winpen.cpp
    HEADERS += streaming/input/wintouchpad.h

    CONFIG += discord-rpc
}

# Developer-only streaming diagnostics. The implementation and menu entries are
# omitted unless the build environment explicitly enables them.
MOONLIGHT_FUNCTION_TESTS_ENABLED = $$(MOONLIGHT_ENABLE_FUNCTION_TESTS)
win32:!winrt:equals(MOONLIGHT_FUNCTION_TESTS_ENABLED, 1) {
    DEFINES += MOONLIGHT_ENABLE_FUNCTION_TESTS
    LIBS += comdlg32.lib
    SOURCES += \
        streaming/input/stylusreplay.cpp \
        streaming/input/stylusreplaytest.cpp \
        streaming/video/stylusreplaypanel.cpp
    HEADERS += \
        streaming/input/stylusreplay.h \
        streaming/input/stylusreplaytest.h \
        streaming/video/stylusreplaypanel.h
}

macx {
    DEFINES += HAVE_MACOS_NATIVE_TOUCHPAD HAVE_PHYSICAL_DS5_HAPTICS

    !disable-prebuilts {
        LIBS += -lssl.3 -lcrypto.3 -lavcodec.63 -lavutil.61 -lswscale.10 -lopus.0 -lSDL2 -lSDL2_ttf -lplacebo
        CONFIG += discord-rpc libplacebo
    }

    # PyroWave is distributed separately from the macOS dependency bundle.
    # Use its pkg-config metadata when the optional shared library is present.
    !disable-prebuilts:!disable-pyrowave:packagesExist(pyrowave-shared) {
        CONFIG += pyrowave
    }

    LIBS += -lobjc -framework VideoToolbox -framework AVFoundation -framework CoreVideo -framework CoreGraphics -framework CoreMedia -framework AppKit -framework UniformTypeIdentifiers -framework Metal -framework MetalFx -framework QuartzCore -framework GameController -framework CoreHaptics

    SOURCES += streaming/audio/dualsensehapticsmac.mm
    HEADERS += streaming/audio/dualsensehapticsmac.h

    # For libsoundio, the CoreAudio renderer and the physical DualSense haptics endpoint
    LIBS += -framework SystemConfiguration -framework CoreAudio -framework AudioUnit -framework AudioToolbox

    CONFIG += ffmpeg soundio
}

SOURCES += \
    backend/nvaddress.cpp \
    backend/networksignature.cpp \
    backend/nvapp.cpp \
    cli/pair.cpp \
    main.cpp \
    backend/computerseeker.cpp \
    backend/identitymanager.cpp \
    backend/nvcomputer.cpp \
    backend/nvhttp.cpp \
    backend/streamqualityprobe.cpp \
    backend/nvpairingmanager.cpp \
    backend/computermanager.cpp \
    backend/boxartmanager.cpp \
    backend/richpresencemanager.cpp \
    cli/commandlineparser.cpp \
    cli/listapps.cpp \
    cli/quitstream.cpp \
    cli/startstream.cpp \
    settings/compatfetcher.cpp \
    settings/devicelocalsettings.cpp \
    settings/mappingfetcher.cpp \
    settings/streamingpreferences.cpp \
    settings/mousemode.cpp \
    streaming/input/abstouch.cpp \
    streaming/input/cursorshapeclassifier.cpp \
    streaming/input/gamepad.cpp \
    streaming/input/input.cpp \
    streaming/input/keyboard.cpp \
    streaming/input/mouse.cpp \
    streaming/input/touchpad.cpp \
    streaming/input/reltouch.cpp \
    streaming/session.cpp \
    streaming/filemappingclient.cpp \
    streaming/filemappingwebsocket.cpp \
    streaming/filemappingprotocoladapter.cpp \
    streaming/filemappingux.cpp \
    streaming/clipboardhelperclient.cpp \
    streaming/clipboardipc.cpp \
    streaming/audio/audio.cpp \
    streaming/audio/dualsensehaptics.cpp \
    streaming/audio/renderers/sdlaud.cpp \
    streaming/bandwidth.cpp \
    gui/computermodel.cpp \
    backend/streamlock.cpp \
    gui/appmodel.cpp \
    streaming/streamutils.cpp \
    backend/autoupdatechecker.cpp \
    backend/updatemanifest.cpp \
    backend/updatefeed.cpp \
    backend/portableupdateinstaller.cpp \
    path.cpp \
    settings/mappingmanager.cpp \
    gui/sdlgamepadkeynavigation.cpp \
    settings/shortcutstore.cpp \
    gui/shortcuttext.cpp \
    gui/windowplacement.cpp \
    gui/windowsdisplaygeometry.cpp \
    gui/windowswindowchrome.cpp \
    gui/perfstatspreview.cpp \
    streaming/video/overlaymanager.cpp \
    streaming/video/overlaymenupanel.cpp \
    streaming/video/overlaystatsbar.cpp \
    streaming/audio/systemvolume.cpp \
    streaming/audio/systemvolumecontroller.cpp \
    streaming/video/overlaybuttonposition.cpp \
    streaming/video/overlaymenubutton.cpp \
    streaming/video/overlaytoast.cpp \
    backend/systemproperties.cpp \
    backend/usbforwardingenvironment.cpp \
    backend/usbforwardingbackend.cpp \
    backend/usbforwardinglocalserver.cpp \
    backend/usbforwardingtunnel.cpp \
    wm.cpp \
    imageutils.cpp \
    pipwbackground.cpp \
    streaming/video/videoenhancement.cpp

HEADERS += \
    versionutils.h \
    gui/perfstatspreview.h \
    backend/pairedcertificate.h \
    SDL_compat.h \
    backend/awdlguard.h \
    backend/nvaddress.h \
    backend/nvapp.h \
    backend/usbforwardingenvironment.h \
    backend/usbforwardingbackend.h \
    backend/usbforwardinglocalserver.h \
    backend/usbforwardingtunnel.h \
    cli/pair.h \
    settings/compatfetcher.h \
    settings/devicelocalsettings.h \
    settings/mappingfetcher.h \
    streaming/video/videoenhancement.h \
    utils.h \
    backend/computerseeker.h \
    backend/identitymanager.h \
    backend/nvcomputer.h \
    backend/hostphysicaldisplaymode.h \
    backend/nvhttp.h \
    backend/streamquality.h \
    backend/streamqualityprobe.h \
    backend/reconnectbudget.h \
    backend/usbforwardingcapability.h \
    backend/nvpairingmanager.h \
    backend/computermanager.h \
    backend/mdnsservicewatcher.h \
    backend/boxartmanager.h \
    backend/richpresencemanager.h \
    cli/commandlineparser.h \
    cli/listapps.h \
    cli/quitstream.h \
    cli/startstream.h \
    settings/streamingpreferences.h \
    streaming/input/cursorshapeclassifier.h \
    streaming/input/penhistory.h \
    streaming/input/input.h \
    streaming/input/gamepadsensorrate.h \
    streaming/input/streamshortcuts.h \
    streaming/input/keyboardstate.h \
    streaming/input/mackeymapping.h \
    streaming/input/mousemodestatus.h \
    streaming/input/remotecursorupdate.h \
    streaming/session.h \
    streaming/videocallbacks.h \
    streaming/filemappingclient.h \
    streaming/filemappingwebsocket.h \
    streaming/filemappingprotocoladapter.h \
    streaming/filemappingux.h \
    streaming/clipboardhelperclient.h \
    streaming/clipboardipc.h \
    streaming/audio/renderers/renderer.h \
    streaming/audio/playbackvolume.h \
    streaming/audio/dualsensehaptics.h \
    streaming/audio/dualsensehapticscalibration.h \
    streaming/audio/dualsensehapticsrouting.h \
    streaming/audio/dualsensehapticsstream.h \
    streaming/audio/dualsensehapticscontrol.h \
    streaming/audio/dualsensehapticsbt.h \
    streaming/audio/renderers/sdl.h \
    gui/computermodel.h \
    backend/streamlock.h \
    gui/appmodel.h \
    streaming/video/decoder.h \
    streaming/bandwidth.h \
    streaming/streamutils.h \
    backend/autoupdatechecker.h \
    backend/updateprompt.h \
    backend/updatemanifest.h \
    backend/updatefeed.h \
    backend/portableupdateinstaller.h \
    path.h \
    settings/mappingmanager.h \
    gui/sdlgamepadkeynavigation.h \
    settings/shortcutbindings.h \
    settings/shortcutstore.h \
    gui/shortcuttext.h \
    gui/windowplacement.h \
    gui/windowsdisplaygeometry.h \
    gui/windowswindowchrome.h \
    streaming/video/overlaymanager.h \
    streaming/video/overlaymenupanel.h \
    streaming/video/overlaystatsbar.h \
    streaming/video/perfstatscatalog.h \
    streaming/video/perfstatssample.h \
    streaming/video/overlaybuttonposition.h \
    streaming/video/overlayeventwakestate.h \
    streaming/video/overlaywindowpolicy.h \
    streaming/video/overlayrasterwindow.h \
    streaming/video/overlaymenubutton.h \
    streaming/video/overlaytoasteventstate.h \
    streaming/video/overlaytoast.h \
    backend/systemproperties.h \
    backend/statusnotifierhost.h \
    gui/quitawareapplication.h \
    imageutils.h \
    pipwbackground.h \
    uifont.h

# Conditional files for non-Steam Link builds
!config_SL: SOURCES += streaming/micstream.cpp
!config_SL: HEADERS += streaming/micstream.h
!config_SL: HEADERS += streaming/macpermissions.h
!config_SL:macx: SOURCES += streaming/macpermissions.mm
!config_SL:!macx: SOURCES += streaming/macpermissions_stub.cpp

# 把红绿灯沉到我们自己那条 bar 的中线上，顺带让 AppKit 的标题栏拖动区覆盖整条 bar
macx {
    HEADERS += \
        gui/macwindowchrome.h \
        streaming/macnotchspace.h \
        streaming/macstreamoverlays.h \
        streaming/video/macqteventpumpinputguard.h \
        streaming/video/overlayeventmonitor_mac.h
    SOURCES += \
        gui/macwindowchrome.mm \
        streaming/macnotchspace.mm \
        streaming/macstreamoverlays.mm \
        streaming/video/macqteventpumpinputguard.mm \
        streaming/video/overlayeventmonitor_mac.mm
}

linux:!config_SL {
    DEFINES += HAVE_LINUX_DISPLAY_EVENT_MONITOR
    HEADERS += streaming/video/overlayeventmonitor_linux.h
    SOURCES += streaming/video/overlayeventmonitor_linux.cpp
}

# Platform-specific renderers and decoders
ffmpeg {
    message(FFmpeg decoder selected)

    DEFINES += HAVE_FFMPEG
    SOURCES += \
        streaming/video/ffmpeg.cpp \
        streaming/video/av1obu.cpp \
        streaming/video/ffmpeg-renderers/genhwaccel.cpp \
        streaming/video/ffmpeg-renderers/sdlvid.cpp \
        streaming/video/ffmpeg-renderers/swframemapper.cpp \
        streaming/video/ffmpeg-renderers/pacer/pacer.cpp

    HEADERS += \
        streaming/video/ffmpeg.h \
        streaming/video/av1obu.h \
        streaming/video/ffmpeg-renderers/renderer.h \
        streaming/video/ffmpeg-renderers/genhwaccel.h \
        streaming/video/ffmpeg-renderers/sdlvid.h \
        streaming/video/ffmpeg-renderers/swframemapper.h \
        streaming/video/ffmpeg-renderers/pacer/pacer.h
}
libva {
    message(VAAPI renderer selected)

    PKGCONFIG += libva
    DEFINES += HAVE_LIBVA
    SOURCES += streaming/video/ffmpeg-renderers/vaapi.cpp
    HEADERS += streaming/video/ffmpeg-renderers/vaapi.h
}
libva-x11 {
    message(VAAPI X11 support enabled)

    PKGCONFIG += libva-x11
    DEFINES += HAVE_LIBVA_X11
}
libva-wayland {
    message(VAAPI Wayland support enabled)

    PKGCONFIG += libva-wayland
    DEFINES += HAVE_LIBVA_WAYLAND
}
libva-drm {
    message(VAAPI DRM support enabled)

    PKGCONFIG += libva-drm
    DEFINES += HAVE_LIBVA_DRM
}
libvdpau {
    message(VDPAU renderer selected)

    DEFINES += HAVE_LIBVDPAU
    SOURCES += streaming/video/ffmpeg-renderers/vdpau.cpp
    HEADERS += streaming/video/ffmpeg-renderers/vdpau.h
}
mmal {
    message(MMAL renderer selected)

    DEFINES += HAVE_MMAL
    SOURCES += streaming/video/ffmpeg-renderers/mmal.cpp
    HEADERS += streaming/video/ffmpeg-renderers/mmal.h

    # We suppress EGL usage when MMAL is available because MMAL has
    # significantly better performance than EGL on the Pi. Setting
    # this option allows EGL usage even if built with MMAL support.
    #
    # It is highly recommended to also build with 'gpuslow' to avoid
    # EGL being preferred if direct DRM rendering is available.
    allow-egl-with-mmal {
        message(Allowing EGL usage with MMAL enabled)

        DEFINES += ALLOW_EGL_WITH_MMAL
    }
}
libdrm {
    message(DRM renderer selected)

    DEFINES += HAVE_DRM
    SOURCES += streaming/video/ffmpeg-renderers/drm.cpp
    HEADERS += streaming/video/ffmpeg-renderers/drm.h

    linux {
        !disable-masterhooks {
            message(Master hooks enabled)
            DEFINES += HAVE_DRM_MASTER_HOOKS
            SOURCES += masterhook.c masterhook_internal.c
            LIBS += -ldl -pthread
        }
    }
}
cuda {
    message(CUDA support enabled)

    DEFINES += HAVE_CUDA
    SOURCES += streaming/video/ffmpeg-renderers/cuda.cpp
    HEADERS += streaming/video/ffmpeg-renderers/cuda.h

    # ffnvcodec uses libdl in cuda_load_functions()/cuda_free_functions()
    LIBS += -ldl
}
libplacebo {
    message(Vulkan support enabled via libplacebo)

    DEFINES += HAVE_LIBPLACEBO_VULKAN
    SOURCES += \
        streaming/video/ffmpeg-renderers/plvk.cpp \
        streaming/video/ffmpeg-renderers/plvk_c.c
    HEADERS += \
        streaming/video/ffmpeg-renderers/plvk.h

    macx {
        SOURCES += streaming/video/ffmpeg-renderers/plvk_objc.mm
    }
}
pyrowave:!config_pyrowave {
    warning(AlkaidLab PyroWave high-bit-depth and color metadata API not found; PyroWave decoder disabled)
    CONFIG -= pyrowave
}
pyrowave:libplacebo:ffmpeg:!config_SL {
    message(PyroWave decoder enabled)

    include(../config.tests/pyrowave/dependency.pri)
    DEFINES += HAVE_PYROWAVE
    SOURCES += streaming/video/pyrowave.cpp streaming/video/pyrowavesurfaces.cpp
    HEADERS += streaming/video/pyrowavesurfaces.h
    HEADERS += streaming/video/pyrowave.h streaming/video/pyrowavecolor.h
}
config_EGL {
    message(EGL renderer selected)

    CONFIG += egl
    DEFINES += HAVE_EGL
    SOURCES += \
        streaming/video/ffmpeg-renderers/eglvid.cpp \
        streaming/video/ffmpeg-renderers/egl_extensions.cpp \
        streaming/video/ffmpeg-renderers/eglimagefactory.cpp
    HEADERS += \
        streaming/video/ffmpeg-renderers/eglvid.h \
        streaming/video/ffmpeg-renderers/eglimagefactory.h
}
config_SL {
    message(Steam Link build configuration selected)

    !disable-prebuilts {
        # Link against our NEON-optimized libopus build
        LIBS += -L$$PWD/../libs/steamlink/lib
        INCLUDEPATH += $$PWD/../libs/steamlink/include
        LIBS += -lopus -larmasm -lNE10
    }

    DEFINES += EMBEDDED_BUILD STEAM_LINK HAVE_SLVIDEO HAVE_SLAUDIO
    LIBS += -lSLVideo -lSLAudio

    SOURCES += \
        streaming/video/slvid.cpp \
        streaming/audio/renderers/slaud.cpp
    HEADERS += \
        streaming/video/slvid.h \
        streaming/audio/renderers/slaud.h
}
win32 {
    HEADERS += streaming/video/ffmpeg-renderers/dxutil.h
    LIBS += -liphlpapi
}
win32:!winrt {
    message(DXVA2 and D3D11VA renderers selected)

    SOURCES += \
        streaming/video/ffmpeg-renderers/dxva2.cpp \
        streaming/video/ffmpeg-renderers/d3d11va.cpp \
        streaming/video/ffmpeg-renderers/amfsession.cpp \
        streaming/video/ffmpeg-renderers/pacer/dxvsyncsource.cpp

    HEADERS += \
        streaming/video/ffmpeg-renderers/dxva2.h \
        streaming/video/ffmpeg-renderers/d3d11va.h \
        streaming/video/ffmpeg-renderers/amfsession.h \
        streaming/video/ffmpeg-renderers/videotexturesampling.h \
        streaming/video/ffmpeg-renderers/pacer/dxvsyncsource.h
}
win32:!winrt {
    message(AMF enabled for AMD Drivers)

    SOURCES += \
        ../third-party/AMF/amf/public/common/AMFFactory.cpp \
        ../third-party/AMF/amf/public/common/AMFSTL.cpp \
        ../third-party/AMF/amf/public/common/Thread.cpp \
        ../third-party/AMF/amf/public/common/TraceAdapter.cpp \
        ../third-party/AMF/amf/public/common/Windows/ThreadWindows.cpp

    INCLUDEPATH += $$PWD/../third-party/AMF/amf
}
macx {
    message(CoreAudio and VideoToolbox renderers selected)

    DEFINES += HAVE_COREAUDIO

    SOURCES += \
        streaming/audio/renderers/coreaudio.cpp \
        streaming/audio/renderers/coreaudiospatial.cpp \
        streaming/video/ffmpeg-renderers/vt_base.mm \
        streaming/video/ffmpeg-renderers/vt_avsamplelayer.mm \
        streaming/video/ffmpeg-renderers/vt_metal.mm

    HEADERS += \
        streaming/audio/renderers/coreaudio.h \
        streaming/audio/renderers/coreaudiospatial.h \
        streaming/video/ffmpeg-renderers/vt.h
}
discord-rpc {
    message(Discord integration enabled)

    LIBS += -ldiscord-rpc
    DEFINES += HAVE_DISCORD
}
embedded {
    message(Embedded build)

    DEFINES += EMBEDDED_BUILD
}
glslow {
    message(GL slow build)

    DEFINES += GL_IS_SLOW
}
vkslow {
    message(Vulkan slow build)

    DEFINES += VULKAN_IS_SLOW
}
gpuslow {
    message(GPU slow build)

    DEFINES += GL_IS_SLOW VULKAN_IS_SLOW
}
wayland {
    message(Wayland extensions enabled)

    DEFINES += HAS_WAYLAND
    SOURCES += streaming/video/ffmpeg-renderers/pacer/waylandvsyncsource.cpp
    HEADERS += streaming/video/ffmpeg-renderers/pacer/waylandvsyncsource.h
}

# Sharing a Qt-owned Wayland surface requires Qt's public Wayland native
# interface and SDL3's external-display properties. Older Qt and genuine SDL2
# builds retain the established SDL-owned window path.
wayland:linux:!android:!config_SL {
    versionAtLeast(QT_VERSION, 6.5.0) {
        # Qt 6.5/6.6 declare QWaylandApplication on Unix unconditionally;
        # QtGui's Wayland feature flag was introduced in Qt 6.7.
        QT_WAYLAND_NATIVE_INTERFACE = true
        versionAtLeast(QT_VERSION, 6.7.0) {
            !qtConfig(wayland): QT_WAYLAND_NATIVE_INTERFACE = false
        }
        equals(QT_WAYLAND_NATIVE_INTERFACE, true) {
            SDL2_PKG_VERSION = $$system(pkg-config --modversion sdl2 2>/dev/null)
            versionAtLeast(SDL2_PKG_VERSION, 2.32.50) {
                CONFIG += qt-sdl-wayland-bridge
            }
        }
    }
}

qt-sdl-wayland-bridge {
    message(Qt/SDL native Wayland bridge enabled)

    DEFINES += HAS_QT_SDL_WAYLAND_BRIDGE
    SOURCES += streaming/waylandqtsdlbridge.cpp streaming/waylandstreamwindow.cpp
    HEADERS += \
        streaming/waylandqtsdlbridge.h \
        streaming/waylandstreamwindow.h \
        streaming/waylandwindowmetrics.h
}

require-qt-sdl-wayland-bridge:!qt-sdl-wayland-bridge {
    error("The AppImage requires Linux, Qt 6.5+, Wayland, and sdl2-compat 2.32.50+")
}

RESOURCES += \
    resources.qrc \
    qml.qrc

TRANSLATIONS += \
    languages/qml_zh_CN.ts \
    languages/qml_de.ts \
    languages/qml_fr.ts \
    languages/qml_nb_NO.ts \
    languages/qml_ru.ts \
    languages/qml_es.ts \
    languages/qml_ja.ts \
    languages/qml_vi.ts \
    languages/qml_th.ts \
    languages/qml_ko.ts \
    languages/qml_hu.ts \
    languages/qml_nl.ts \
    languages/qml_sv.ts \
    languages/qml_tr.ts \
    languages/qml_uk.ts \
    languages/qml_zh_TW.ts \
    languages/qml_el.ts \
    languages/qml_hi.ts \
    languages/qml_it.ts \
    languages/qml_pt.ts \
    languages/qml_pt_BR.ts \
    languages/qml_pl.ts \
    languages/qml_cs.ts \
    languages/qml_he.ts \
    languages/qml_ckb.ts \
    languages/qml_lt.ts \
    languages/qml_et.ts \
    languages/qml_bg.ts \
    languages/qml_eo.ts \
    languages/qml_ta.ts

# Additional import path used to resolve QML modules in Qt Creator's code model
QML_IMPORT_PATH =

# Additional import path used to resolve QML modules just for Qt Quick Designer
QML_DESIGNER_IMPORT_PATH =

win32:CONFIG(release, debug|release): LIBS += -L$$OUT_PWD/../moonlight-common-c/release/ -lmoonlight-common-c
else:win32:CONFIG(debug, debug|release): LIBS += -L$$OUT_PWD/../moonlight-common-c/debug/ -lmoonlight-common-c
else:unix: LIBS += -L$$OUT_PWD/../moonlight-common-c/ -lmoonlight-common-c

INCLUDEPATH += $$PWD/../moonlight-common-c/moonlight-common-c/src
DEPENDPATH += $$PWD/../moonlight-common-c/moonlight-common-c/src

win32:CONFIG(release, debug|release): LIBS += -L$$OUT_PWD/../qmdnsengine/release/ -lqmdnsengine
else:win32:CONFIG(debug, debug|release): LIBS += -L$$OUT_PWD/../qmdnsengine/debug/ -lqmdnsengine
else:unix: LIBS += -L$$OUT_PWD/../qmdnsengine/ -lqmdnsengine

INCLUDEPATH += $$PWD/../qmdnsengine/qmdnsengine/src/include $$PWD/../qmdnsengine
DEPENDPATH += $$PWD/../qmdnsengine/qmdnsengine/src/include $$PWD/../qmdnsengine

win32:CONFIG(release, debug|release): LIBS += -L$$OUT_PWD/../h264bitstream/release/ -lh264bitstream
else:win32:CONFIG(debug, debug|release): LIBS += -L$$OUT_PWD/../h264bitstream/debug/ -lh264bitstream
else:unix: LIBS += -L$$OUT_PWD/../h264bitstream/ -lh264bitstream

INCLUDEPATH += $$PWD/../h264bitstream
DEPENDPATH += $$PWD/../h264bitstream

!winrt {
    win32:CONFIG(release, debug|release): LIBS += -L$$OUT_PWD/../AntiHooking/release/ -lAntiHooking
    else:win32:CONFIG(debug, debug|release): LIBS += -L$$OUT_PWD/../AntiHooking/debug/ -lAntiHooking

    INCLUDEPATH += $$PWD/../AntiHooking
    DEPENDPATH += $$PWD/../AntiHooking
}

unix:!macx: {
    isEmpty(PREFIX) {
        PREFIX = /usr/local
    }
    isEmpty(BINDIR) {
        BINDIR = bin
    }
    isEmpty(DATADIR) {
        DATADIR = share
    }

    target.path = $$PREFIX/$$BINDIR/

    desktop.files = deploy/linux/com.moonlight_stream.Moonlight.desktop
    desktop.path = $$PREFIX/$$DATADIR/applications/

    icons.files = res/moonlight.svg
    icons.path = $$PREFIX/$$DATADIR/icons/hicolor/scalable/apps/

    appstream.files = deploy/linux/com.moonlight_stream.Moonlight.appdata.xml
    appstream.path = $$PREFIX/$$DATADIR/metainfo/

    INSTALLS += target desktop icons appstream
}
win32 {
    RC_ICONS = moonlight.ico
    QMAKE_TARGET_COMPANY = Moonlight V+ Project
    QMAKE_TARGET_DESCRIPTION = Moonlight V+ for PC Game Streaming Client
    QMAKE_TARGET_PRODUCT = Moonlight V+ for PC

    CONFIG -= embed_manifest_exe
    QMAKE_LFLAGS += /MANIFEST:embed /MANIFESTINPUT:$${PWD}/Moonlight.exe.manifest
}
macx {
    # Create Info.plist in object dir with the correct version string
    system(cp $$PWD/Info.plist $$OUT_PWD/Info.plist)
    system(sed -i -e 's/VERSION/$$MOONLIGHT_NUMERIC_VERSION/g' $$OUT_PWD/Info.plist)

    QMAKE_INFO_PLIST = $$OUT_PWD/Info.plist

    APP_BUNDLE_RESOURCES.files = moonlight.icns
    APP_BUNDLE_RESOURCES.path = Contents/Resources

    APP_BUNDLE_PLIST.files = $$OUT_PWD/Info.plist
    APP_BUNDLE_PLIST.path = Contents

    QMAKE_BUNDLE_DATA += APP_BUNDLE_RESOURCES APP_BUNDLE_PLIST

    !disable-prebuilts {
        APP_BUNDLE_FRAMEWORKS.files = $$files(../libs/mac/Frameworks/*.framework, true) $$files(../libs/mac/lib/*.dylib, true)
        APP_BUNDLE_FRAMEWORKS.path = Contents/Frameworks

        QMAKE_BUNDLE_DATA += APP_BUNDLE_FRAMEWORKS

        QMAKE_RPATHDIR += @executable_path/../Frameworks
    }
}

VERSION = "$$MOONLIGHT_NUMERIC_VERSION"
