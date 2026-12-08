// A private offscreen clipboard and cache; never reads the system pasteboard.
#include "streaming/filetransfer/filematerializer.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QSaveFile>
#include <QUrl>

#include <atomic>

namespace {
std::atomic<int> changeCount{ 0 };
}

extern "C" void ClipboardHelperSetBackgroundActivationPolicy()
{
    // main() calls this twice on macOS: before QGuiApplication exists (the
    // production early-policy hook) and after construction. The pre-
    // construction call has no Qt state to inspect; all mock setup runs on
    // the post-construction call, when the offscreen platform and clipboard
    // are initialized.
    if (QGuiApplication::instance() == nullptr) {
        return;
    }
    if (QGuiApplication::platformName() != QStringLiteral("offscreen") ||
        qEnvironmentVariableIsEmpty("MOONLIGHT_TEST_CACHE") ||
        qEnvironmentVariableIsEmpty("MOONLIGHT_TEST_OBSERVATION")) {
        qFatal("inbound mock requires an isolated offscreen clipboard and cache");
    }
    setMaterializedFileCacheRootForTest(qEnvironmentVariable("MOONLIGHT_TEST_CACHE"));
    QClipboard* clipboard = QGuiApplication::clipboard();
    QObject::connect(
        clipboard, &QClipboard::dataChanged, clipboard,
        [clipboard]() {
            ++changeCount;
            const QMimeData* mime = clipboard->mimeData();
            QJsonArray urls;
            if (mime != nullptr) {
                for (const QUrl& url : mime->urls()) {
                    urls.append(url.toString());
                }
            }
            QSaveFile output(qEnvironmentVariable("MOONLIGHT_TEST_OBSERVATION"));
            if (output.open(QIODevice::WriteOnly)) {
                output.write(QJsonDocument(QJsonObject{ { QStringLiteral("urls"), urls },
                                                        { QStringLiteral("text"),
                                                          mime ? mime->text() : QString() } })
                                 .toJson(QJsonDocument::Compact));
                output.commit();
            }
        },
        Qt::DirectConnection);
    clipboard->setText(QStringLiteral("existing local clipboard"));
}

extern "C" int ClipboardHelperPasteboardChangeCount()
{
    return changeCount.load();
}
extern "C" bool ClipboardHelperIsFinderPasteboard()
{
    return false;
}
extern "C" bool ClipboardHelperWritePasteboardCompound(const char*, const unsigned char*, int)
{
    return false;
}

#include "../clipboard_file_pasteboard_stub.h"
