// Native pasteboard shims for this test's Qt offscreen clipboard. These must
// never call NSPasteboard: running the regression must not inspect or modify
// the user's system clipboard.
#include <QClipboard>
#include <QGuiApplication>
#include <QObject>

static bool finderPasteboard = false;

void setFinderPasteboardForTest(bool isFinder)
{
    finderPasteboard = isFinder;
}

extern "C" int ClipboardHelperPasteboardChangeCount()
{
    static int count = 0;
    static const bool connected = [] {
        QClipboard* clipboard = QGuiApplication::clipboard();
        if (clipboard == nullptr) {
            return false;
        }
        QObject::connect(clipboard, &QClipboard::dataChanged, clipboard, [] { ++count; });
        return true;
    }();
    return connected ? count : -1;
}

extern "C" bool ClipboardHelperIsFinderPasteboard()
{
    return finderPasteboard;
}

extern "C" bool ClipboardHelperWritePasteboardCompound(const char*, const unsigned char*, int)
{
    // Exercise ClipboardSync's Qt fallback; no native pasteboard exists here.
    return false;
}

#include "../clipboard_file_pasteboard_stub.h"

void replaceFilePasteboardOnWriteForTest(const QString& path)
{
    replacementPathForTest = path;
}
