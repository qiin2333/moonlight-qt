// Included by one native stub translation unit per isolated macOS test.
#pragma once

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QUrl>

extern "C" int ClipboardHelperPasteboardChangeCount();

static QString replacementPathForTest;
static const QString HostFilesMarker = QStringLiteral("application/x-moonlight-host-files");

bool ClipboardHelperOwnsFilePasteboard(const QByteArray& token)
{
    const auto* mime = QGuiApplication::clipboard()->mimeData();
    return !token.isEmpty() && mime && mime->data(HostFilesMarker) == token;
}

bool ClipboardHelperWriteFilePasteboard(const QList<QUrl>& urls, const QByteArray& token,
                                        int expectedChangeCount)
{
    if (ClipboardHelperPasteboardChangeCount() != expectedChangeCount) {
        return false;
    }
    auto* mime = new QMimeData;
    mime->setUrls(urls);
    mime->setData(HostFilesMarker, token);
    auto* clipboard = QGuiApplication::clipboard();
    clipboard->setMimeData(mime);
    if (!replacementPathForTest.isEmpty()) {
        auto* replacement = new QMimeData;
        replacement->setUrls({ QUrl::fromLocalFile(replacementPathForTest) });
        replacementPathForTest.clear();
        clipboard->setMimeData(replacement);
    }
    return true;
}
