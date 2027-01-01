QT = core network testlib
CONFIG += console testcase c++17
CONFIG -= app_bundle
TARGET = easytier_protocol
INCLUDEPATH += ../../app/backend
SOURCES += main.cpp ../../app/backend/easytierprotocol.cpp
win32 {
    contains(QT_ARCH, arm64): arch = arm64
    else: arch = x64
    cryptoDir = $$PWD/../../libs/windows/lib/$$arch
    INCLUDEPATH += $$PWD/../../libs/windows/include/$$arch
    LIBS += -L$$cryptoDir -llibcrypto

    CONFIG(debug, debug|release): variant = debug
    else: variant = release
    dlls = $$files($$cryptoDir/libcrypto*.dll)
    for(dll, dlls) {
        QMAKE_POST_LINK += $$escape_expand(\\n\\t) $$QMAKE_COPY $$shell_quote($$shell_path($$dll)) $$shell_quote($$shell_path($$OUT_PWD/$$variant/))
    }
} else {
    CONFIG += link_pkgconfig
    PKGCONFIG += openssl
}
