QT += core
QT -= gui
CONFIG += console c++17
CONFIG -= app_bundle
TARGET = keyboard_state
INCLUDEPATH += ../../app ../../moonlight-common-c/moonlight-common-c/src
win32 {
    equals(QT_ARCH, arm64): INCLUDEPATH += ../../libs/windows/include/arm64/SDL2
    else: INCLUDEPATH += ../../libs/windows/include/x64/SDL2
}
macx: INCLUDEPATH += ../../libs/mac/include/SDL2
unix:!macx {
    CONFIG += link_pkgconfig
    PKGCONFIG += sdl2
}
SOURCES += main.cpp
HEADERS += ../../app/streaming/input/streamshortcuts.h
HEADERS += ../../app/streaming/input/keyboardstate.h ../../app/streaming/input/mackeymapping.h
