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

# Exercise the bundled cache's flush and expiry semantics without a multicast socket.
mdns = $$PWD/../../qmdnsengine/qmdnsengine/src
INCLUDEPATH += $$mdns/include $$PWD/../../qmdnsengine
HEADERS += $$appdir/backend/mdnsservicewatcher.h $$mdns/include/qmdnsengine/cache.h $$mdns/src/cache_p.h
SOURCES += mdnswatcher.cpp $$mdns/src/cache.cpp $$mdns/src/record.cpp $$mdns/src/message.cpp \
           $$mdns/src/service.cpp $$mdns/src/query.cpp $$mdns/src/dns.cpp $$mdns/src/bitmap.cpp $$mdns/src/mdns.cpp
