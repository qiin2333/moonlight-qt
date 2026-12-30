QT += gui qml network svg testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle
INCLUDEPATH += ../../app
SOURCES += main.cpp ../../app/streaming/video/overlaystatsbar.cpp
HEADERS += ../../app/streaming/video/overlayrasterwindow.h \
           ../../app/streaming/video/overlaystatsbar.h
