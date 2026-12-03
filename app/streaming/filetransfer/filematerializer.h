#pragma once

#include "fileoffer.h"

#include <QTemporaryDir>
#include <QLockFile>
#include <QUrl>
#include <atomic>
#include <memory>

// A completed download remains private until its owner publishes its root URLs.
struct MaterializedFiles
{
    std::shared_ptr<QTemporaryDir> directory;
    std::shared_ptr<QLockFile> lock;
    QList<QUrl> roots;
    QString error;
};

// Remove unlocked caches older than seven days, retaining current clipboard URLs.
QString materializedFileCacheRoot();
#ifdef MOONLIGHT_CLIPBOARD_TESTING
void setMaterializedFileCacheRootForTest(const QString& path);
#endif

void cleanupMaterializedFiles(const QList<QUrl>& protectedUrls, const QString& cacheRoot);

MaterializedFiles materializeFiles(const FileOffer& offer, VirtualFiles::Source& source,
                                   const std::atomic_bool& cancelled);
