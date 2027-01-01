QT += core concurrent testlib
QT -= gui
CONFIG += c++17 console
CONFIG -= app_bundle
TARGET = stream_lock
INCLUDEPATH += $$PWD/../../app
HEADERS += ../../app/backend/streamlock.h
SOURCES += main.cpp ../../app/backend/streamlock.cpp

win32 {
    contains(QT_ARCH, arm64): arch = arm64
    else: arch = x64
    cryptoDir = $$PWD/../../libs/windows/lib/$$arch
    INCLUDEPATH += $$PWD/../../libs/windows/include/$$arch $$PWD/../../libs/windows/include
    LIBS += -L$$cryptoDir -llibcrypto
    CONFIG(debug, debug|release): variant = debug
    else: variant = release
    dlls = $$files($$cryptoDir/libcrypto*.dll)
    for(dll, dlls) {
        QMAKE_POST_LINK += $$escape_expand(\\n\\t) $$QMAKE_COPY $$shell_quote($$shell_path($$dll)) $$shell_quote($$shell_path($$OUT_PWD/$$variant/))
    }
}
macx {
    INCLUDEPATH += $$PWD/../../libs/mac/include
    LIBS += -L$$PWD/../../libs/mac/lib -lcrypto.3
}
unix:!macx {
    CONFIG += link_pkgconfig
    PKGCONFIG += libcrypto
}
