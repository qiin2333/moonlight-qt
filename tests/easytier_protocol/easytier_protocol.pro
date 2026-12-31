QT = core network testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TARGET = easytier_protocol
INCLUDEPATH += ../../app/backend
SOURCES += main.cpp ../../app/backend/easytierprotocol.cpp
win32 {
    INCLUDEPATH += $$PWD/../../libs/windows/include/x64
    LIBS += -L$$PWD/../../libs/windows/lib/x64 -llibcrypto
} else {
    CONFIG += link_pkgconfig
    PKGCONFIG += openssl
}
