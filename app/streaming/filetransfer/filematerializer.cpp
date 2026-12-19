#include "filematerializer.h"

#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QStorageInfo>
#include <QUrl>
#include <fcntl.h>
#include <sys/stat.h>

#ifdef MOONLIGHT_CLIPBOARD_TESTING
static QString testCacheRoot;
void setMaterializedFileCacheRootForTest(const QString& path)
{
    testCacheRoot = path;
}
#endif

QString materializedFileCacheRoot()
{
#ifdef MOONLIGHT_CLIPBOARD_TESTING
    Q_ASSERT(!testCacheRoot.isEmpty());
    return testCacheRoot;
#else
    return QDir::tempPath() + QStringLiteral("/moonlight-clipboard-cache");
#endif
}

void cleanupMaterializedFiles(const QList<QUrl>& protectedUrls, const QString& cacheRoot)
{
    if (QFileInfo(cacheRoot).isSymLink())
        return;
    const QDir temp(cacheRoot);
    const auto dirs = temp.entryInfoList({ QStringLiteral("item-*") },
                                         QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addDays(-7);
    for (const QFileInfo& info : dirs) {
        QFile ownership(info.filePath() + QStringLiteral("/.moonlight-owned"));
        if (QFileInfo(ownership).isSymLink() || !ownership.open(QIODevice::ReadOnly) ||
            ownership.readAll() != QByteArrayLiteral("moonlight-clipboard-cache-v1")) {
            continue;
        }
        ownership.close();
        const QFileInfo marker(info.filePath() + QStringLiteral("/.moonlight-complete"));
        if (marker.isSymLink()) {
            continue;
        }
        const QDateTime age =
            marker.isFile() ? marker.lastModified().toUTC() : info.lastModified().toUTC();
        if (age >= cutoff) {
            continue;
        }
        // Active downloads hold this lock regardless of their duration.
        QLockFile lock(info.filePath() + QStringLiteral("/.moonlight-lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0)) {
            continue;
        }
        bool protectedPath = false;
        const QString prefix = info.absoluteFilePath() + QLatin1Char('/');
        for (const QUrl& url : protectedUrls) {
            if (url.isLocalFile() && QDir::cleanPath(url.toLocalFile()).startsWith(prefix)) {
                protectedPath = true;
                break;
            }
        }
        if (!protectedPath) {
            QDir dir(info.absoluteFilePath());
            for (const QFileInfo& child : dir.entryInfoList(
                     QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
                if (child.fileName() == QStringLiteral(".moonlight-lock"))
                    continue;
                if (child.isDir() && !child.isSymLink())
                    QDir(child.filePath()).removeRecursively();
                else
                    QFile::remove(child.filePath());
            }
            lock.unlock();
            QDir().rmdir(info.absoluteFilePath());
        }
    }
}

MaterializedFiles materializeFiles(const FileOffer& offer, VirtualFiles::Source& source,
                                   const std::atomic_bool& cancelled)
{
    MaterializedFiles result;
    const QString cacheRoot = materializedFileCacheRoot();
    if (QFileInfo(cacheRoot).isSymLink() || !QDir().mkpath(cacheRoot) ||
        !QFile::setPermissions(cacheRoot, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                              QFileDevice::ExeOwner)) {
        result.error = QStringLiteral("cannot create private cache directory");
        return result;
    }
    result.directory = std::make_shared<QTemporaryDir>(cacheRoot + QStringLiteral("/item-XXXXXX"));
    if (!result.directory->isValid()) {
        result.error = QStringLiteral("cannot create temporary directory");
        return result;
    }
    result.lock =
        std::make_shared<QLockFile>(result.directory->filePath(QStringLiteral(".moonlight-lock")));
    result.lock->setStaleLockTime(0);
    if (!result.lock->tryLock(0)) {
        result.error = QStringLiteral("cannot lock temporary directory");
        return result;
    }
    QFile ownership(result.directory->filePath(QStringLiteral(".moonlight-owned")));
    if (!ownership.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        ownership.write(QByteArrayLiteral("moonlight-clipboard-cache-v1")) !=
            QByteArrayLiteral("moonlight-clipboard-cache-v1").size()) {
        result.error = QStringLiteral("cannot mark temporary directory");
        return result;
    }
    ownership.close();
    // Keep space available for the OS and other applications. Recheck during
    // long transfers because another process may consume disk space meanwhile.
    constexpr qint64 reserveBytes = 256LL * 1024 * 1024;
    QStorageInfo storage(result.directory->path());
    if (!storage.isValid() || !storage.isReady() || storage.bytesAvailable() < reserveBytes ||
        offer.totalSize > static_cast<quint64>(storage.bytesAvailable() - reserveBytes)) {
        result.error = QStringLiteral("insufficient temporary disk space");
        return result;
    }
    quint64 sinceSpaceCheck = 0;
    QDir container(result.directory->path());
    if (!container.mkdir(QStringLiteral("files"))) {
        result.error = QStringLiteral("cannot create temporary content directory");
        return result;
    }
    QDir base(container.filePath(QStringLiteral("files")));
    QSet<QString> roots;
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    for (size_t i = 0; i < offer.entries.size(); ++i) {
        if (cancelled.load()) {
            result.error = QStringLiteral("cancelled");
            return result;
        }
        const auto& entry = offer.entries[i];
        QString relative = QString::fromStdU16String(entry.path);
        relative.replace(QLatin1Char('\\'), QLatin1Char('/'));
        const QString root = relative.section(QLatin1Char('/'), 0, 0);
        if (!roots.contains(root)) {
            roots.insert(root);
            result.roots.append(QUrl::fromLocalFile(base.filePath(root)));
        }
        const QString path = base.filePath(relative);
        if (entry.dir) {
            if (!base.mkpath(relative)) {
                result.error = QStringLiteral("cannot create directory");
                return result;
            }
            continue;
        }
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            result.error = QStringLiteral("cannot create file");
            return result;
        }
        auto reader = source.open(i, 0);
        quint64 written = 0;
        if (entry.size == 0 && reader->read(buffer.data(), 1) != 0) {
            result.error = QStringLiteral("download or file write failed");
            return result;
        }
        while (written < entry.size && !cancelled.load()) {
            const auto count =
                reader->read(buffer.data(), static_cast<std::uint32_t>(buffer.size()));
            if (count <= 0 || static_cast<quint64>(count) > entry.size - written ||
                file.write(buffer.constData(), count) != count) {
                result.error = QStringLiteral("download or file write failed");
                return result;
            }
            written += static_cast<quint64>(count);
            sinceSpaceCheck += static_cast<quint64>(count);
            if (sinceSpaceCheck >= 16ULL * 1024 * 1024) {
                storage.refresh();
                if (!storage.isValid() || !storage.isReady() ||
                    storage.bytesAvailable() < reserveBytes) {
                    result.error = QStringLiteral("insufficient temporary disk space");
                    return result;
                }
                sinceSpaceCheck = 0;
            }
        }
        if (cancelled.load()) {
            result.error = QStringLiteral("cancelled");
            return result;
        }
        if (!file.flush()) {
            result.error = QStringLiteral("file write failed");
            return result;
        }
        if (entry.mtime > 0) {
            file.setFileTime(QDateTime::fromSecsSinceEpoch(entry.mtime),
                             QFileDevice::FileModificationTime);
        }
    }
    // Set directory times after their children are created, which otherwise
    // would update the parent directory's modification time again.
    for (auto it = offer.entries.rbegin(); it != offer.entries.rend(); ++it) {
        if (cancelled.load()) {
            result.error = QStringLiteral("cancelled");
            return result;
        }
        if (it->dir && it->mtime > 0) {
            QString relative = QString::fromStdU16String(it->path);
            relative.replace(QLatin1Char('\\'), QLatin1Char('/'));
            const struct timespec times[2] = { { 0, UTIME_OMIT },
                                               { static_cast<time_t>(it->mtime), 0 } };
            ::utimensat(AT_FDCWD, QFile::encodeName(base.filePath(relative)).constData(), times, 0);
        }
    }
    return result;
}
