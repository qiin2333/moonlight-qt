#include "streaming/filetransfer/filematerializer.h"
#include <QCoreApplication>
#include <QDir>
#include <limits>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <cstring>
#include <cstdio>

class Reader : public VirtualFiles::Reader
{
public:
    Reader(QByteArray data, bool fail, std::atomic_bool* cancel)
        : data(std::move(data)), fail(fail), cancel(cancel)
    {
    }
    std::int64_t read(void* out, std::uint32_t size) override
    {
        if (fail)
            return -1;
        const auto n = qMin(static_cast<qsizetype>(size), data.size() - pos);
        if (n == 0)
            return 0;
        std::memcpy(out, data.constData() + pos, static_cast<size_t>(n));
        pos += n;
        if (cancel)
            cancel->store(true);
        return n;
    }

private:
    QByteArray data;
    qsizetype pos = 0;
    bool fail;
    std::atomic_bool* cancel;
};
class Source : public VirtualFiles::Source
{
public:
    bool fail = false;
    std::atomic_bool* cancel = nullptr;
    std::unique_ptr<VirtualFiles::Reader> open(std::size_t index, std::uint64_t) override
    {
        return std::make_unique<Reader>(index == 2 ? QByteArray() : QByteArray("payload"), fail,
                                        cancel);
    }
};
int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    FileOffer offer;
    offer.entries = { { u"folder", 0, true, 1700000000 },
                      { u"folder\\a.txt", 7, false, 0 },
                      { u"empty.txt", 0, false, 0 } };
    Source source;
    std::atomic_bool cancelled(false);
    QString dir;
    {
        auto result = materializeFiles(offer, source, cancelled);
        if (!result.error.isEmpty() || result.roots.size() != 2)
            return 1;
        dir = result.directory->path();
        QFile file(dir + "/files/folder/a.txt");
        if (!file.open(QIODevice::ReadOnly) || file.readAll() != "payload" ||
            !QFileInfo::exists(dir + "/files/empty.txt") ||
            QFileInfo(dir + "/files/folder").lastModified().toSecsSinceEpoch() != 1700000000)
            return 2;
    }
    if (QFileInfo::exists(dir))
        return 3;
    source.fail = true;
    {
        auto result = materializeFiles(offer, source, cancelled);
        dir = result.directory->path();
        if (result.error.isEmpty())
            return 4;
    }
    if (QFileInfo::exists(dir))
        return 5;
    source.fail = false;
    source.cancel = &cancelled;
    {
        auto result = materializeFiles(offer, source, cancelled);
        dir = result.directory->path();
        if (result.error != QStringLiteral("cancelled"))
            return 6;
    }
    if (QFileInfo::exists(dir))
        return 7;
    // Old completed caches are collected; current clipboard references and
    // unfinished downloads stay available.
    QTemporaryDir root;
    QTemporaryDir old(root.path() + "/item-XXXXXX");
    QTemporaryDir protectedDir(root.path() + "/item-XXXXXX");
    QTemporaryDir unfinished(root.path() + "/item-XXXXXX");
    QTemporaryDir locked(root.path() + "/item-XXXXXX");
    QTemporaryDir foreign(root.path() + "/item-XXXXXX");
    if (!old.isValid() || !protectedDir.isValid() || !unfinished.isValid() || !locked.isValid() ||
        !foreign.isValid())
        return 8;
    for (const QString& path : { old.path(), protectedDir.path(), locked.path(), foreign.path() }) {
        QFile owner(path + "/.moonlight-owned");
        if (!owner.open(QIODevice::WriteOnly) ||
            owner.write(path == foreign.path() ? "not-owned" : "moonlight-clipboard-cache-v1") < 0)
            return 9;
        owner.close();
        QFile marker(path + "/.moonlight-complete");
        if (!marker.open(QIODevice::WriteOnly) ||
            !marker.setFileTime(QDateTime::currentDateTimeUtc().addDays(-8),
                                QFileDevice::FileModificationTime))
            return 9;
    }
    QLockFile active(locked.path() + "/.moonlight-lock");
    if (!active.tryLock(0))
        return 10;
    cleanupMaterializedFiles({ QUrl::fromLocalFile(protectedDir.path() + "/files/a.txt") },
                             root.path());
    if (QFileInfo::exists(old.path()) || !QFileInfo::exists(protectedDir.path()) ||
        !QFileInfo::exists(unfinished.path()) || !QFileInfo::exists(locked.path()) ||
        !QFileInfo::exists(foreign.path()))
        return 10;
    offer.totalSize = std::numeric_limits<quint64>::max();
    cancelled.store(false);
    source.cancel = nullptr;
    if (materializeFiles(offer, source, cancelled).error !=
        QStringLiteral("insufficient temporary disk space"))
        return 11;
    std::puts("file_materializer=passed");
    return 0;
}
