QT += core dbus
QT -= gui
CONFIG += console c++17
CONFIG -= app_bundle
TEMPLATE = app
TARGET = status_notifier_host
SOURCES += main.cpp
HEADERS += ../../app/backend/statusnotifierhost.h
