QT += core
QT -= gui
CONFIG += c++17 console
CONFIG -= app_bundle

TARGET = update_manifest
TEMPLATE = app

INCLUDEPATH += $$PWD/../../app
HEADERS += ../../app/backend/updatemanifest.h
SOURCES += main.cpp ../../app/backend/updatemanifest.cpp
RESOURCES += fixtures.qrc

# The verifier links OpenSSL directly. Bundle its DLLs so the test does not rely
# on a developer's PATH or an unrelated OpenSSL installation on CI.
win32 {
    contains(QT_ARCH, arm64): manifestArch = arm64
    else: manifestArch = x64
    LIBS += -L$$PWD/../../libs/windows/lib/$$manifestArch
    INCLUDEPATH += $$PWD/../../libs/windows/include/$$manifestArch $$PWD/../../libs/windows/include
    LIBS += -llibssl -llibcrypto -lws2_32

    CONFIG(debug, debug|release): manifestConfig = debug
    else: manifestConfig = release
    manifestDlls = $$files($$PWD/../../libs/windows/lib/$$manifestArch/libcrypto*.dll)
    manifestDlls += $$files($$PWD/../../libs/windows/lib/$$manifestArch/libssl*.dll)
    for(manifestDll, manifestDlls) {
        QMAKE_POST_LINK += $$escape_expand(\\n\\t) $$QMAKE_COPY $$shell_quote($$shell_path($$manifestDll)) $$shell_quote($$shell_path($$OUT_PWD/$$manifestConfig/))
    }
}
macx {
    # Use the bundled OpenSSL like the app: CI runners have no usable system
    # openssl.pc, and the bundled dylibs are universal for both arch jobs.
    INCLUDEPATH += $$PWD/../../libs/mac/include
    LIBS += -L$$PWD/../../libs/mac/lib -lssl.3 -lcrypto.3
}
unix:!macx {
    CONFIG += link_pkgconfig
    PKGCONFIG += openssl
}
