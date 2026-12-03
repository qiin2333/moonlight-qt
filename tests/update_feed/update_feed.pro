QT += core network QT -= gui CONFIG += c++ 17 console CONFIG -= app_bundle

    TARGET = update_feed TEMPLATE = app

        INCLUDEPATH +=
    $$PWD /../../ app HEADERS +=../../ app / backend / updatemanifest.h../../ app / backend /
                                updatefeed.h../../ app / versionutils.h SOURCES +=
    main.cpp../../ app / backend / updatemanifest.cpp../../ app / backend /
    updatefeed.cpp RESOURCES +=../ update_manifest /
                               fixtures.qrc

#The verifier links OpenSSL directly.Bundle its DLLs so the test does not rely
#on a developer's PATH or an unrelated OpenSSL installation on CI.
                               win32
{
    contains(QT_ARCH, arm64)
        : feedArch = arm64 else : feedArch = x64 LIBS +=
                                  -L$$PWD /../../ libs / windows / lib / $$feedArch INCLUDEPATH +=
                                  $$PWD /../../ libs / windows / include / $$feedArch $$PWD /../../
                                  libs / windows / include LIBS += -llibssl - llibcrypto -
                                                                   lws2_32

                                                                   CONFIG(debug, debug | release)
        : feedConfig = debug else
        : feedConfig = release feedDlls =
              $$files($$PWD /../../ libs / windows / lib / $$feedArch / libcrypto *.dll) feedDlls +=
          $$files($$PWD /../../ libs / windows / lib / $$feedArch / libssl *.dll) for (feedDll,
                                                                                       feedDlls)
    {
        QMAKE_POST_LINK +=
            $$escape_expand(\\n\\t) $$QMAKE_COPY $$shell_quote($$shell_path($$feedDll))
                $$shell_quote($$shell_path($$OUT_PWD / $$feedConfig /))
    }
}
unix
{
    CONFIG += link_pkgconfig PKGCONFIG += openssl
}
