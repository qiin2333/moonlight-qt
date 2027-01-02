QT += core gui network
CONFIG += c++17
!macx {
    CONFIG -= app_bundle
}

TARGET = moonlight-clipboard-helper
TEMPLATE = app

include(../globaldefs.pri)

INCLUDEPATH += $$PWD/../app

SOURCES += \
    main.cpp \
    ../app/streaming/clipboardipc.cpp \
    ../app/streaming/clipboardsync.cpp

macx {
    SOURCES += macos.mm ../app/streaming/filetransfer/filematerializer.cpp
    HEADERS += ../app/streaming/filetransfer/filematerializer.h

    # Build the helper as its own LSUIElement app bundle. A bare executable
    # inside the main app bundle is attributed to that bundle by Launch
    # Services, so macOS gives the helper a second Dock icon (with a launch
    # bounce) as soon as it creates its NSApplication — setActivationPolicy
    # cannot take the tile back. A bundle of its own with LSUIElement keeps
    # the process out of the Dock from check-in on.
    CONFIG += app_bundle

    # Create Info.plist in the object dir with the correct version string.
    # Write to a distinct generated file: an in-source build (PWD == OUT_PWD)
    # would otherwise copy the template onto itself, and sed would then strip
    # the VERSION placeholders from the tracked source file. Quote every path
    # so checkouts or build dirs containing spaces survive the shell commands.
    system(cp $$shell_quote($$PWD/Info.plist) $$shell_quote($$OUT_PWD/Info.generated.plist))
    HELPER_VERSION = $$cat($$PWD/../app/version.txt)
    system(sed -i -e 's/VERSION/$$HELPER_VERSION/g' $$shell_quote($$OUT_PWD/Info.generated.plist))

    QMAKE_INFO_PLIST = $$OUT_PWD/Info.generated.plist
}

HEADERS += \
    ../app/streaming/clipboardipc.h \
    ../app/streaming/clipboardlogging.h \
    ../app/streaming/clipboardsync.h

# KDE Plasma 6.8 and other compositors expose only ext_data_control_v1, which
# Qt does not implement. Bind it directly when wayland-scanner is available.
linux:!android:versionAtLeast(QT_VERSION, 6.5.0) {
    # QWaylandApplication is unconditional on Unix in 6.5/6.6. From 6.7
    # onwards it is only declared when QtGui has Wayland support.
    QT_WAYLAND_NATIVE_INTERFACE = true
    versionAtLeast(QT_VERSION, 6.7.0) {
        !qtConfig(wayland): QT_WAYLAND_NATIVE_INTERFACE = false
    }
    equals(QT_WAYLAND_NATIVE_INTERFACE, true):packagesExist(wayland-client):system(command -v wayland-scanner >/dev/null) {
        CONFIG += ext-data-control
        CONFIG += link_pkgconfig
        PKGCONFIG += wayland-client
    }
}

ext-data-control {
    DEFINES += HAS_WAYLAND_EXT_DATA_CONTROL
    PROTOCOL_DIR = $$PWD/../app/streaming/wayland
    EXT_PROTOCOL_XML = $$PROTOCOL_DIR/protocols/ext-data-control-v1.xml

    # Generate the client header and public code into the build tree at qmake
    # time with a fixed stem, so the #include in waylandextdatacontrol.cpp
    # resolves and make sees ordinary source files.
    EXT_GENERATED_H = $$OUT_PWD/wayland-ext-data-control-client-protocol.h
    EXT_GENERATED_C = $$OUT_PWD/wayland-ext-data-control-protocol.c
    !system(wayland-scanner client-header $$shell_quote($$EXT_PROTOCOL_XML) $$shell_quote($$EXT_GENERATED_H)): \
        error(wayland-scanner failed to generate $$EXT_GENERATED_H)
    !system(wayland-scanner public-code $$shell_quote($$EXT_PROTOCOL_XML) $$shell_quote($$EXT_GENERATED_C)): \
        error(wayland-scanner failed to generate $$EXT_GENERATED_C)

    INCLUDEPATH += $$OUT_PWD
    SOURCES += $$EXT_GENERATED_C
    HEADERS += $$EXT_GENERATED_H
    CLEAN_FILES += $$EXT_GENERATED_H $$EXT_GENERATED_C
    SOURCES += ../app/streaming/wayland/waylandextdatacontrol.cpp
    HEADERS += ../app/streaming/wayland/waylandextdatacontrol.h
    HEADERS += ../app/streaming/wayland/clipboardpipe.h
}

unix:!macx {
    isEmpty(PREFIX) {
        PREFIX = /usr/local
    }
    isEmpty(BINDIR) {
        BINDIR = bin
    }

    target.path = $$PREFIX/$$BINDIR/
    INSTALLS += target
}

# Files the host copied (clipboard kind 4)
SOURCES += ../app/streaming/filetransfer/fileoffer.cpp
HEADERS += ../app/streaming/filetransfer/fileoffer.h ../app/streaming/filetransfer/virtualfilesource.h
win32 {
    SOURCES += ../app/streaming/filetransfer/virtualfileclipboard_win.cpp
    HEADERS += ../app/streaming/filetransfer/virtualfileclipboard_win.h
    LIBS += -lole32 -lshell32 -luser32
}

win32: SOURCES += ../app/streaming/filetransfer/filedroptransfer.cpp
