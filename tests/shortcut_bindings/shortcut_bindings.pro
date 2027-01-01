QT += core gui testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TARGET = shortcut_bindings
INCLUDEPATH += ../../app
SOURCES += main.cpp ../../app/settings/shortcutstore.cpp
HEADERS += ../../app/settings/shortcutstore.h ../../app/settings/shortcutbindings.h
