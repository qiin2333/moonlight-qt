QT += core gui svg testlib concurrent
CONFIG += console c++17
CONFIG -= app_bundle
INCLUDEPATH += ../../app
SOURCES += main.cpp ../../app/streaming/video/overlaymenupanel.cpp
SOURCES += pendingvolume.cpp ../../app/streaming/audio/systemvolumecontroller.cpp
HEADERS += \
    ../../app/streaming/video/overlayrasterwindow.h \
    ../../app/streaming/video/overlaymenupanel.h
RESOURCES += fonts.qrc
