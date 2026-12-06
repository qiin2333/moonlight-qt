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

    # Create Info.plist in the object dir with the correct version string
    system(cp $$PWD/Info.plist $$OUT_PWD/Info.plist)
    HELPER_VERSION = $$cat($$PWD/../app/version.txt)
    system(sed -i -e 's/VERSION/$$HELPER_VERSION/g' $$OUT_PWD/Info.plist)

    QMAKE_INFO_PLIST = $$OUT_PWD/Info.plist
}

HEADERS += \
    ../app/streaming/clipboardipc.h \
    ../app/streaming/clipboardlogging.h \
    ../app/streaming/clipboardsync.h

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
