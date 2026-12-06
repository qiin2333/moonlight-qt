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
