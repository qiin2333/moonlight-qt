QT += core network gui
CONFIG += c++17 console
CONFIG -= app_bundle
TARGET = host_routes
appdir = $$PWD/../../app
INCLUDEPATH += $$appdir $$PWD/../../moonlight-common-c/moonlight-common-c/src
SOURCES += main.cpp $$appdir/backend/nvcomputer.cpp $$appdir/backend/nvaddress.cpp $$appdir/backend/nvapp.cpp
macx: QMAKE_LFLAGS += -Wl,-dead_strip
unix:!macx {
    QMAKE_CXXFLAGS += -ffunction-sections -fdata-sections
    QMAKE_LFLAGS += -Wl,--gc-sections
}
RESOURCES += ../clipboard_payload_routing/fixtures.qrc
