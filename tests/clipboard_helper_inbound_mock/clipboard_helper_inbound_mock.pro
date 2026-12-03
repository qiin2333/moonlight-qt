QT += core gui network
CONFIG += c++17 console
CONFIG -= app_bundle
TEMPLATE = app
TARGET = clipboard_helper_inbound_mock
DEFINES += MOONLIGHT_CLIPBOARD_TESTING

INCLUDEPATH += ../../app
SOURCES += ../../clipboard-helper/main.cpp \
           ../../app/streaming/clipboardipc.cpp \
           ../../app/streaming/clipboardsync.cpp \
           ../../app/streaming/filetransfer/fileoffer.cpp \
           ../../app/streaming/filetransfer/filematerializer.cpp \
           native_stub.cpp
HEADERS += ../../app/streaming/clipboardsync.h \
           ../../app/streaming/clipboardipc.h \
           ../../app/streaming/filetransfer/fileoffer.h \
           ../../app/streaming/filetransfer/filematerializer.h
