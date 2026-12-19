// Native pasteboard test double. No system clipboard is accessed: the test
// helper always runs with Qt's offscreen platform.
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QMetaObject>
#include <QMimeData>
#include <QTimer>
#include <QUrl>

#include <atomic>

namespace {
std::atomic<int> changeCount{ 0 };
std::atomic<bool> finderCopy{ false };
std::atomic<bool> scheduled{ false };
}

extern "C" void ClipboardHelperSetBackgroundActivationPolicy() {}

extern "C" int ClipboardHelperPasteboardChangeCount()
{
    if (QGuiApplication::platformName() == QStringLiteral("offscreen") &&
        !qEnvironmentVariableIsEmpty("MOONLIGHT_TEST_FILE") && !scheduled.exchange(true)) {
        // start() is called on the engine thread. Inject via the GUI event loop
        // only after the production helper has attached its change listener.
        QMetaObject::invokeMethod(
            QGuiApplication::instance(),
            [] {
                QTimer::singleShot(500, [] {
                    auto* mime = new QMimeData;
                    mime->setUrls(
                        { QUrl::fromLocalFile(qEnvironmentVariable("MOONLIGHT_TEST_FILE")) });
                    QImage icon(2, 2, QImage::Format_RGB32);
                    icon.fill(Qt::red);
                    mime->setImageData(icon);
                    finderCopy.store(true);
                    ++changeCount;
                    QGuiApplication::clipboard()->setMimeData(mime);
                });
            },
            Qt::QueuedConnection);
    }
    return changeCount.load();
}

extern "C" bool ClipboardHelperIsFinderPasteboard()
{
    return finderCopy.load();
}

extern "C" bool ClipboardHelperWritePasteboardCompound(const char*, const unsigned char*, int)
{
    return false;
}

#include "../clipboard_file_pasteboard_stub.h"
