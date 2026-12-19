QT += core gui network
CONFIG += c++17 console
CONFIG -= app_bundle
TEMPLATE = app
TARGET = file_materializer
INCLUDEPATH += ../../app
SOURCES += main.cpp ../../app/streaming/filetransfer/filematerializer.cpp
HEADERS += ../../app/streaming/filetransfer/filematerializer.h
