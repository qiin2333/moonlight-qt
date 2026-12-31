QT = core network testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
win32: LIBS += -ladvapi32 -liphlpapi
INCLUDEPATH += ../../app/backend
SOURCES += main.cpp ../../app/backend/easytierruntime.cpp ../../app/backend/nvaddress.cpp
