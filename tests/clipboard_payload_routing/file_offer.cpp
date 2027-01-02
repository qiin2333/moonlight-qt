// Files the host copied (clipboard kind 4): offer validation and the
// downloader that feeds a paste, against a loopback TLS server.

#include "streaming/filetransfer/fileoffer.h"
#ifdef Q_OS_WIN
#include "streaming/filetransfer/streamfiledrop.h"
#endif
#ifdef Q_OS_MACOS
#include "streaming/filetransfer/filematerializer.h"
#endif

#include <QCoreApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QtEndian>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

#include <atomic>
#include <functional>
#include <thread>
#ifdef Q_OS_MACOS
#include <sys/stat.h>
#endif

#ifdef Q_OS_MACOS
void setFinderPasteboardForTest(bool isFinder);
void replaceFilePasteboardOnWriteForTest(const QString& path);
#endif

namespace {

bool check(bool value, const char* name, QTextStream& err)
{
    if (!value) {
        err << "FAIL: " << name << '\n';
    }
    return value;
}

QByteArray fixture(const char* name)
{
    QFile file(QStringLiteral(":/clipboard-test/") + QString::fromLatin1(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

const QString kId =
    QStringLiteral("0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d0b5e3a8c1d2f4a6b8c9d0e1f2a3b4c5d");

QByteArray offerJson(const QJsonArray& files, const QString& id = kId)
{
    return QJsonDocument(QJsonObject{ { "version", 2 },
                                      { "id", id },
                                      { "type", "files" },
                                      { "source", "clipboard" },
                                      { "files", files } })
        .toJson(QJsonDocument::Compact);
}

QJsonObject file(const QString& path, double size, bool dir = false)
{
    return QJsonObject{
        { "path", path }, { "size", size }, { "dir", dir }, { "mtime", 1700000000 }
    };
}

bool parses(const QByteArray& json)
{
    FileOffer offer;
    return FileOffer::parse(json, offer);
}

// Serves GET /api/v1/file-transfer/<id>/<index> from `files`, honouring "Range: bytes=N-".
class FileServer : public QTcpServer
{
public:
    QSslCertificate certificate{ fixture("server.pem") };
    QSslKey key{ fixture("server-key.pem"), QSsl::Rsa };
    QList<QByteArray> files;
    QList<QByteArray> ranges; // Range header of each request, empty when none
    QList<QByteArray> paths;  // path of each request
    std::function<QByteArray(int index, const QByteArray& body, qint64 offset)> respond;
    bool holdResponses = false;
    int holdIndex = -1;
    int connectionCount = 0;
    QList<QPair<QPointer<QSslSocket>, QByteArray>> heldResponses;
    void releaseResponses()
    {
        holdResponses = false;
        holdIndex = -1;
        for (const auto& held : heldResponses) {
            if (held.first) {
                held.first->write(held.second);
                held.first->flush();
                if (held.second.contains("Connection: close\r\n")) {
                    held.first->disconnectFromHost();
                }
            }
        }
        heldResponses.clear();
    }

protected:
    void incomingConnection(qintptr descriptor) override
    {
        ++connectionCount;
        auto* socket = new QSslSocket(this);
        socket->setSocketDescriptor(descriptor);
        socket->setLocalCertificate(certificate);
        socket->setPrivateKey(key);
        socket->setPeerVerifyMode(QSslSocket::VerifyNone);
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QSslSocket::readyRead, this, [this, socket, buffer]() {
            *buffer += socket->readAll();
            const int end = buffer->indexOf("\r\n\r\n");
            if (end < 0) {
                return;
            }
            const QByteArray head = buffer->left(end);
            buffer->remove(0, end + 4);
            const QList<QByteArray> lines = head.split('\n');
            const QByteArray path = lines.value(0).split(' ').value(1);
            QByteArray range;
            for (const QByteArray& line : lines) {
                if (line.toLower().startsWith("range:")) {
                    range = line.mid(line.indexOf(':') + 1).trimmed();
                }
            }
            ranges.append(range);
            paths.append(path);
            const int index = path.mid(path.lastIndexOf('/') + 1).toInt();
            const QByteArray body = files.value(index);
            qint64 offset = 0;
            if (range.startsWith("bytes=")) {
                offset = range.mid(6, range.size() - 7).toLongLong();
            }
            QByteArray response;
            if (respond) {
                response = respond(index, body, offset);
            } else if (offset > 0) {
                const QByteArray part = body.mid(offset);
                response = "HTTP/1.1 206 Partial Content\r\nContent-Length: " +
                           QByteArray::number(part.size()) + "\r\nContent-Range: bytes " +
                           QByteArray::number(offset) + "-" + QByteArray::number(body.size() - 1) +
                           "/" + QByteArray::number(body.size()) + "\r\n\r\n" + part;
            } else {
                response = "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                           "\r\n\r\n" + body;
            }
            if (holdResponses || index == holdIndex) {
                heldResponses.append(qMakePair(QPointer<QSslSocket>(socket), response));
            } else {
                socket->write(response);
                socket->flush();
                if (response.contains("Connection: close\r\n")) {
                    socket->disconnectFromHost();
                }
            }
        });
        socket->startServerEncryption();
    }
};

#ifdef Q_OS_MACOS
// Captures a real file-pull response over the same pinned TLS path used by
// the helper. It never connects to a paired host or the system pasteboard.
class ChunkServer : public QTcpServer
{
public:
    struct Post
    {
        QByteArray method;
        QByteArray path;
        QByteArray body;
        QByteArray error;
    };
    QSslCertificate certificate{ fixture("server.pem") };
    QSslKey key{ fixture("server-key.pem"), QSsl::Rsa };
    QList<Post> posts;

protected:
    void incomingConnection(qintptr descriptor) override
    {
        auto* socket = new QSslSocket(this);
        socket->setSocketDescriptor(descriptor);
        socket->setLocalCertificate(certificate);
        socket->setPrivateKey(key);
        socket->setPeerVerifyMode(QSslSocket::VerifyNone);
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QSslSocket::readyRead, this, [this, socket, buffer]() {
            buffer->append(socket->readAll());
            const int end = buffer->indexOf("\r\n\r\n");
            if (end < 0)
                return;
            const auto lines = buffer->left(end).split('\n');
            const auto request = lines.value(0).trimmed().split(' ');
            qint64 length = -1;
            QByteArray error;
            for (const QByteArray& line : lines) {
                if (line.toLower().startsWith("content-length:")) {
                    length = line.mid(line.indexOf(':') + 1).trimmed().toLongLong();
                } else if (line.toLower().startsWith("x-file-transfer-error:")) {
                    error = line.mid(line.indexOf(':') + 1).trimmed();
                }
            }
            if (length < 0 || buffer->size() < end + 4 + length)
                return;
            posts.append(
                { request.value(0), request.value(1), buffer->mid(end + 4, length), error });
            buffer->clear();
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
        });
        socket->startServerEncryption();
    }
};
#endif

// Reads entry `index` from `offset` to the end on a plain thread (a paste
// target blocks like this), while this thread keeps the server running.
struct ReadResult
{
    QByteArray bytes;
    bool failed = false;
    VirtualFiles::Failure failure = VirtualFiles::Failure::Other;
};

ReadResult readAll(VirtualFiles::Source& source, std::size_t index, std::uint64_t offset = 0,
                   std::uint32_t chunk = 65536)
{
    ReadResult result;
    std::atomic_bool finished = false;
    std::thread reader([&]() {
        auto stream = source.open(index, offset);
        QByteArray buffer(static_cast<int>(chunk), Qt::Uninitialized);
        while (true) {
            const std::int64_t got = stream->read(buffer.data(), chunk);
            if (got < 0) {
                result.failed = true;
                result.failure = stream->failure();
                break;
            }
            if (got == 0) {
                break;
            }
            result.bytes.append(buffer.constData(), static_cast<int>(got));
        }
        finished = true;
    });
    // The loopback server runs on this thread: keep it serving until the reader
    // is done (a stalled download ends on the reader's own timeout).
    while (!finished) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    reader.join();
    return result;
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray pullJson(const QJsonObject& overrides)
{
    QJsonObject obj{ { "ticket", "0123456789abcdef0123456789abcdef" },
                     { "id", kId },
                     { "index", 2 },
                     { "offset", 0 },
                     { "length", 4096 } };
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        obj.insert(it.key(), it.value());
    }
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

bool runLocalFileOffers(QTextStream& err)
{
    bool ok = true;
    QTemporaryDir tmp;
    if (!check(tmp.isValid(), "temporary folder", err)) {
        return false;
    }
    const QDir root(tmp.path());
    QByteArray big(LocalFileOffers::MAX_CHUNK + 1000, Qt::Uninitialized);
    for (int i = 0; i < big.size(); ++i) {
        big[i] = static_cast<char>((i * 17) & 0xFF);
    }
    root.mkpath(QStringLiteral("dir/sub"));
    ok &= check(writeFile(root.filePath("a.txt"), "hello") &&
                    writeFile(root.filePath("dir/b.bin"), big),
                "fixture files", err);
#ifdef Q_OS_WIN
    StreamFileDrop batch;
    batch.take(StreamFileDrop::File, 7, 7, 1, "test.txt");
    ok &= check(batch.take(StreamFileDrop::Complete, 7, 7, 2).isEmpty(), "reject stale generation",
                err);
    batch.take(StreamFileDrop::File, 7, 8, 1, "test.txt");
    ok &=
        check(batch.take(StreamFileDrop::Complete, 8, 8, 1).isEmpty(), "reject wrong window", err);
    batch.take(StreamFileDrop::File, 7, 7, 2, "test.txt");
    ok &= check(batch.take(StreamFileDrop::Complete, 7, 7, 2).size() == 1, "accept current file",
                err);
    LocalFileOffers::Item snapshot;
    const auto path = root.filePath("drop.txt");
    ok &= check(writeFile(path, "abc") && LocalFileOffers::snapshotDrop(path, snapshot).isEmpty() &&
                    LocalFileOffers::readDrop(snapshot, 0, 3).bytes == "abc" &&
                    !writeFile(path, "xyz"),
                "live drop blocks same-size writes", err);
    snapshot.dropLock.reset();
    QFile writer(path);
    ok &= check(writer.open(QIODevice::ReadWrite) &&
                    !LocalFileOffers::snapshotDrop(path, snapshot).isEmpty(),
                "drop refuses active writer", err);
    writer.close();
    ok &= check(writeFile(path, "abcd") &&
                    LocalFileOffers::readDrop(snapshot, 0, 3).error == "changed",
                "released snapshot cannot read a changed source", err);
    QFile::remove(path);
    ok &= check(LocalFileOffers::snapshotDrop(tmp.path(), snapshot) == "directory",
                "drop rejects directory", err);
#endif
    // A link inside a copied folder is left out (only checked where one can be made).
    bool linked = false;
#ifndef Q_OS_WIN
    linked = QFile::link(root.filePath("a.txt"), root.filePath("dir/link.txt"));
    ok &= check(linked, "link fixture", err);
#endif

    LocalFileOffers local;
    QByteArray json;
    QString error;
    ok &= check(local.add({ root.filePath("a.txt"), root.filePath("dir") }, json, &error),
                "copied files are offered", err);
    FileOffer offer;
    ok &= check(FileOffer::parse(json, offer), "the offer passes the host's rules", err);
    ok &= check(offer.entries.size() == 4 && offer.entries[0].path == u"a.txt" &&
                    offer.entries[1].path == u"dir" && offer.entries[1].dir &&
                    offer.entries[2].path == u"dir\\b.bin" &&
                    offer.entries[2].size == static_cast<quint64>(big.size()) &&
                    offer.entries[3].path == u"dir\\sub" &&
                    offer.totalSize == static_cast<quint64>(big.size()) + 5,
                linked ? "folders listed before their contents, links left out"
                       : "folders listed before their contents",
                err);

    auto chunk = local.read(offer.id, 2, 0, LocalFileOffers::MAX_CHUNK);
    ok &= check(chunk.error.isEmpty() && chunk.bytes == big.left(LocalFileOffers::MAX_CHUNK),
                "a chunk is read from the start", err);
    chunk = local.read(offer.id, 2, LocalFileOffers::MAX_CHUNK, LocalFileOffers::MAX_CHUNK);
    ok &= check(chunk.error.isEmpty() && chunk.bytes == big.mid(LocalFileOffers::MAX_CHUNK),
                "the last chunk is shorter", err);
    chunk = local.read(offer.id, 0, 1, 2);
    ok &= check(chunk.error.isEmpty() && chunk.bytes == "el", "a chunk from an offset", err);
    chunk = local.read(offer.id, 0, 5, 10);
    ok &= check(chunk.error.isEmpty() && chunk.bytes.isEmpty(), "reading at the end gives nothing",
                err);
    ok &= check(local.read(offer.id, 0, 6, 1).error == "range", "past the end is refused", err);
    ok &= check(local.read(offer.id, 1, 0, 1).error == "not_found", "a folder has no bytes", err);
    ok &= check(local.read(offer.id, 9, 0, 1).error == "not_found", "no such entry", err);
    ok &= check(local.read(kId, 0, 0, 1).error == "not_found", "no such offer", err);

    {
        // Another file put in its place, with the same size and modification
        // time, between two chunks: the second chunk is refused.
        ok &= check(local.read(offer.id, 2, 0, 16).error.isEmpty(), "first chunk before the swap",
                    err);
        const QString target = root.filePath("dir/b.bin");
        const QDateTime mtime = QFileInfo(target).lastModified();
        const QString swap = root.filePath("dir/swap.tmp");
        writeFile(swap, QByteArray(big.size(), 'z'));
        QFile swapped(swap);
        swapped.open(QIODevice::ReadWrite);
        swapped.setFileTime(mtime, QFileDevice::FileModificationTime);
        swapped.close();
        QFile::remove(target);
        QFile::rename(swap, target);
        ok &= check(QFileInfo(target).size() == big.size() &&
                        QFileInfo(target).lastModified() == mtime,
                    "replacement fixture has the same size and time", err);
        ok &= check(local.read(offer.id, 2, 16, 16).error == "changed",
                    "a file replaced with the same size and time is refused", err);
    }
    {
        // Same size, another modification time: possibly another file.
        QFile same(root.filePath("a.txt"));
        same.open(QIODevice::ReadWrite);
        same.write("HELLO");
        same.setFileTime(QDateTime::currentDateTime().addSecs(-3600),
                         QFileDevice::FileModificationTime);
        same.close();
        ok &= check(local.read(offer.id, 0, 0, 5).error == "changed",
                    "a file rewritten with the same size", err);
    }
    writeFile(root.filePath("a.txt"), "changed!");
    ok &= check(local.read(offer.id, 0, 0, 5).error == "changed", "a file that changed size", err);
    QFile::remove(root.filePath("a.txt"));
    ok &= check(local.read(offer.id, 0, 0, 5).error == "gone", "a file that went away", err);

    root.mkpath(QStringLiteral("other"));
    writeFile(root.filePath("other/A.TXT"), "x");
    writeFile(root.filePath("dir/a.txt"), "y");
    ok &= check(!local.add({ root.filePath("other/A.TXT"), root.filePath("dir/a.txt") }, json),
                "two copied files with the same name are refused", err);
    ok &= check(!local.add({ root.filePath("missing") }, json), "a missing path is refused", err);

#ifdef Q_OS_MACOS
    {
        const QString fifo = root.filePath("dir/pipe");
        ok &= check(::mkfifo(QFile::encodeName(fifo).constData(), 0600) == 0, "FIFO fixture", err);
        ok &= check(!local.add({ fifo }, json), "a FIFO is refused", err);
        ok &= check(!local.add({ root.filePath("dir") }, json), "a nested FIFO is refused", err);
        QFile::remove(fifo);
        const QString replaced = root.filePath("replace.txt");
        FileOffer replacement;
        ok &= check(writeFile(replaced, "hello") && local.add({ replaced }, json) &&
                        FileOffer::parse(json, replacement),
                    "regular file offered before FIFO replacement", err);
        QFile::remove(replaced);
        ok &= check(::mkfifo(QFile::encodeName(replaced).constData(), 0600) == 0,
                    "replacement FIFO fixture", err);
        ok &= check(!local.read(replacement.id, 0, 0, 5).error.isEmpty(),
                    "file replaced with FIFO cannot block a pull", err);
    }
#endif

    for (int i = 0; i < LocalFileOffers::MAX_OFFERS; ++i) {
        local.add({ root.filePath("dir/a.txt") }, json);
    }
    ok &= check(local.read(offer.id, 2, 0, 1).error == "not_found",
                "the oldest offer is forgotten past the limit", err);
    local.clear();

    FilePull pull;
    ok &= check(FilePull::parse(pullJson({}), pull) && pull.index == 2 && pull.length == 4096 &&
                    pull.ticket.size() == 32,
                "a chunk request parses", err);
    ok &= check(!FilePull::parse(pullJson({ { "ticket", "../x" } }), pull), "bad ticket", err);
    ok &= check(!FilePull::parse(pullJson({ { "id", "x" } }), pull), "bad offer id", err);
    ok &= check(!FilePull::parse(pullJson({ { "length", 0 } }), pull), "empty chunk", err);
    ok &= check(
        !FilePull::parse(pullJson({ { "length", double(LocalFileOffers::MAX_CHUNK + 1) } }), pull),
        "chunk over the limit", err);
    ok &= check(!FilePull::parse(pullJson({ { "offset", -1 } }), pull), "negative offset", err);
    ok &= check(!FilePull::parse(pullJson({ { "index", 1.5 } }), pull), "fractional index", err);
    return ok;
}

#ifdef Q_OS_MACOS
bool runMacOutboundFileTransfer(QTextStream& err, bool finderOrigin)
{
    bool ok = true;
    ChunkServer server;
    if (!check(!server.certificate.isNull() && !server.key.isNull() &&
                   server.listen(QHostAddress::LocalHost),
               "outbound file server listening", err)) {
        return false;
    }
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("测试 文件.txt"));
    const QByteArray contents("macOS file contents\n");
    if (!check(directory.isValid() && writeFile(path, contents), "outbound file fixture", err)) {
        return false;
    }
    ClipboardSyncHostContext host;
    host.address = QStringLiteral("127.0.0.1");
    host.httpsPort = server.serverPort();
    host.serverCertificate = server.certificate;
    ClipboardSync sync(host);
    QList<QByteArray> outbound;
    QObject::connect(&sync, &ClipboardSync::outboundFrame,
                     [&outbound](const QByteArray& frame) { outbound.append(frame); });
    auto* clipboard = QGuiApplication::clipboard();
    clipboard->setText(QStringLiteral("initial"));
    sync.start();
    auto* copied = new QMimeData;
    copied->setUrls({ QUrl::fromLocalFile(path) });
    if (finderOrigin) {
        // Finder exposes its file icon as an image and a file path as text;
        // neither flavor must be sent when its native file marker is present.
        QImage icon(2, 2, QImage::Format_RGB32);
        icon.fill(Qt::red);
        copied->setImageData(icon);
        copied->setText(path);
    }
    setFinderPasteboardForTest(finderOrigin);
    clipboard->setMimeData(copied);
    setFinderPasteboardForTest(false);

    auto wait = [](const std::function<bool()>& condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        return condition();
    };
    if (!check(wait([&] { return !outbound.isEmpty(); }) && outbound.size() == 1 &&
                   outbound.first().size() >= 10 &&
                   outbound.first()[1] == ClipboardSync::KIND_FILE_OFFER,
               "copied file emits only a kind 4 offer, not its icon or path", err)) {
        sync.stop();
        return false;
    }
    FileOffer offer;
    if (!check(FileOffer::parse(outbound.first().mid(10), offer) && offer.entries.size() == 1 &&
                   offer.entries[0].size == quint64(contents.size()) &&
                   offer.entries[0].path == std::u16string(u"测试 文件.txt") &&
                   !outbound.first().contains(directory.path().toUtf8()),
               "outbound offer describes the copied file", err)) {
        sync.stop();
        return false;
    }
    auto pull = [&](const QString& ticket, int offset, int length) {
        const QByteArray payload = pullJson({ { "ticket", ticket },
                                              { "id", offer.id },
                                              { "index", 0 },
                                              { "offset", offset },
                                              { "length", length } });
        QByteArray frame;
        frame.append(char(1));
        frame.append(char(ClipboardSync::KIND_FILE_PULL));
        const quint32 token = 0;
        const quint32 size = qToLittleEndian(quint32(payload.size()));
        frame.append(reinterpret_cast<const char*>(&token), sizeof(token));
        frame.append(reinterpret_cast<const char*>(&size), sizeof(size));
        frame.append(payload);
        sync.handleIncomingFrame(frame.constData(), frame.size());
    };
    const QString firstTicket = QStringLiteral("00000000000000000000000000000001");
    const QString secondTicket = QStringLiteral("00000000000000000000000000000002");
    pull(firstTicket, 0, 5);
    ok &= check(wait([&] { return server.posts.size() >= 1; }),
                "host receives first requested chunk", err);
    pull(secondTicket, 5, contents.size() - 5);
    ok &= check(wait([&] { return server.posts.size() >= 2; }),
                "host receives second requested chunk", err);
    if (server.posts.size() >= 2) {
        const QByteArray prefix("/api/v1/file-transfer/chunk/");
        ok &= check(server.posts[0].method == "POST" && server.posts[1].method == "POST" &&
                        server.posts[0].path == prefix + firstTicket.toLatin1() &&
                        server.posts[1].path == prefix + secondTicket.toLatin1() &&
                        server.posts[0].body + server.posts[1].body == contents &&
                        server.posts[0].error.isEmpty() && server.posts[1].error.isEmpty(),
                    "kind 5 requests return exact file bytes to their HTTPS tickets", err);
    }
    const QString missingTicket = QStringLiteral("00000000000000000000000000000003");
    QFile::remove(path);
    pull(missingTicket, 0, 5);
    ok &=
        check(wait([&] { return server.posts.size() >= 3; }) && server.posts[2].method == "POST" &&
                  server.posts[2].path ==
                      QByteArray("/api/v1/file-transfer/chunk/") + missingTicket.toLatin1() &&
                  server.posts[2].body.isEmpty() && server.posts[2].error == "gone",
              "a removed file sends a gone error instead of bytes", err);
    sync.stop();
    clipboard->clear();
    return ok;
}

bool runMacChatImageCopy(QTextStream& err)
{
    auto* clipboard = QGuiApplication::clipboard();
    clipboard->setText(QStringLiteral("initial"));
    ClipboardSync sync;
    QList<QByteArray> outbound;
    QObject::connect(&sync, &ClipboardSync::outboundFrame,
                     [&outbound](const QByteArray& frame) { outbound.append(frame); });
    sync.start();
    auto* copied = new QMimeData;
    const QString path = QDir::temp().filePath(QStringLiteral("聊天 图片.png"));
    copied->setUrls({ QUrl::fromLocalFile(path) });
    copied->setText(path);
    QImage image(2, 2, QImage::Format_RGB32);
    image.fill(Qt::red);
    copied->setImageData(image);
    setFinderPasteboardForTest(false);
    clipboard->setMimeData(copied);
    const bool ok = check(outbound.size() == 1 && outbound.first().size() >= 10 &&
                              outbound.first()[1] == ClipboardSync::KIND_PNG &&
                              !outbound.first().contains(path.toUtf8()),
                          "chat image with a file URL syncs as PNG without its path", err);
    sync.stop();
    clipboard->clear();
    return ok;
}

// Exercise failure handling through ClipboardSync itself, not only Reader:
// the prior clipboard must survive and incomplete downloads must be removed.
bool runMacInboundFailures(FileServer& server, const ClipboardSyncHostContext& host,
                           QTextStream& err)
{
    bool ok = true;
    auto* clipboard = QGuiApplication::clipboard();
    const QDir cache(materializedFileCacheRoot());
    const auto cacheItems = [&] {
        return cache.entryList({ QStringLiteral("item-*") }, QDir::Dirs | QDir::NoDotAndDotDot);
    };
    const auto wait = [](const std::function<bool()>& condition) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        return condition();
    };
    const auto incoming = [](ClipboardSync& sync, const QByteArray& payload) {
        QByteArray frame;
        frame.append(char(1));
        frame.append(char(ClipboardSync::KIND_FILE_OFFER));
        const quint32 token = 0, size = qToLittleEndian(quint32(payload.size()));
        frame.append(reinterpret_cast<const char*>(&token), 4);
        frame.append(reinterpret_cast<const char*>(&size), 4);
        frame.append(payload);
        QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                                  Q_ARG(QByteArray, frame));
    };

    // Both scenarios finish file 0 before file 1 fails. Hold the failing
    // reply until we have checked that the staging file really exists.
    for (bool truncate : { false, true }) {
        clipboard->setText(QStringLiteral("keep prior clipboard"));
        ClipboardSync sync(host);
        sync.start();
        int changes = 0;
        QObject::connect(clipboard, &QClipboard::dataChanged, &sync, [&] { ++changes; });
        server.files = { QByteArray("hello"), QByteArray("world") };
        server.holdIndex = 1;
        server.respond = [truncate](int index, const QByteArray& body, qint64) {
            if (index == 0) {
                return QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n") + body;
            }
            if (truncate) {
                return QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                                  "Connection: close\r\n\r\nwo");
            }
            return QByteArray("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
        };
        incoming(sync, offerJson({ file("first.txt", 5), file("second.txt", 5) }));
        const bool held = wait([&] { return !server.heldResponses.isEmpty(); });
        ok &= check(held, "second file response held after first download", err);
        const QStringList pending = cacheItems();
        const QString staged =
            pending.size() == 1
                ? cache.filePath(pending.first() + QStringLiteral("/files/first.txt"))
                : QString();
        QFile first(staged);
        ok &= check(first.open(QIODevice::ReadOnly) && first.readAll() == "hello",
                    "first downloaded file is staged before second fails", err);
        first.close();
        ok &= check(clipboard->text() == QStringLiteral("keep prior clipboard") && changes == 0,
                    "partial file offer does not replace clipboard", err);
        server.releaseResponses();
        ok &= check(wait([&] { return cacheItems().isEmpty(); }),
                    "failed multi-file download removes temporary files", err);
        ok &= check(clipboard->text() == QStringLiteral("keep prior clipboard") && changes == 0,
                    truncate ? "truncated download preserves clipboard"
                             : "missing second file preserves clipboard",
                    err);
        sync.stop();
    }
    server.respond = nullptr;

    // The TCP connection is observed only after a temporary directory has
    // been created; its later removal marks the completed failure callback.
    clipboard->setText(QStringLiteral("keep on bad certificate"));
    auto wrongHost = host;
    wrongHost.serverCertificate = QSslCertificate(fixture("other.pem"));
    ClipboardSync sync(wrongHost);
    sync.start();
    int changes = 0;
    QObject::connect(clipboard, &QClipboard::dataChanged, &sync, [&] { ++changes; });
    const int connections = server.connectionCount;
    const int requests = server.paths.size();
    incoming(sync, offerJson({ file("protected.txt", 5) }));
    ok &= check(wait([&] { return server.connectionCount > connections; }),
                "bad certificate download connects to test server", err);
    ok &= check(wait([&] { return cacheItems().isEmpty(); }),
                "bad certificate download removes temporary files", err);
    ok &= check(server.paths.size() == requests &&
                    clipboard->text() == QStringLiteral("keep on bad certificate") && changes == 0,
                "unpaired server receives no HTTP request and clipboard stays unchanged", err);
    sync.stop();
    clipboard->clear();
    return ok;
}

// The macOS "Host Settings" toggle disables host -> client file downloads
// without touching text/image sync. Verify the disabled gate makes no HTTP
// request and leaves the clipboard alone, that text still applies while
// disabled, and that re-enabling resumes downloads.
bool runMacDisabledFileSync(FileServer& server, const ClipboardSyncHostContext& host,
                            QTextStream& err)
{
    bool ok = true;
    auto* clipboard = QGuiApplication::clipboard();
    server.files = { QByteArray("hello") };
    server.respond = nullptr;
    clipboard->setText(QStringLiteral("keep prior clipboard"));

    ClipboardSync sync(host);
    int changes = 0;
    QObject::connect(clipboard, &QClipboard::dataChanged, &sync, [&] { ++changes; });
    sync.setFileClipboardSyncEnabled(false);
    sync.start();

    const auto sendOffer = [&sync](const QByteArray& payload) {
        QByteArray frame;
        frame.append(char(1));
        frame.append(char(ClipboardSync::KIND_FILE_OFFER));
        const quint32 token = 0, size = qToLittleEndian(quint32(payload.size()));
        frame.append(reinterpret_cast<const char*>(&token), 4);
        frame.append(reinterpret_cast<const char*>(&size), 4);
        frame.append(payload);
        QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                                  Q_ARG(QByteArray, frame));
    };
    const auto sendText = [&sync](const QByteArray& text) {
        QByteArray frame;
        frame.append(char(1));
        frame.append(char(ClipboardSync::KIND_TEXT));
        const quint32 token = 0, size = qToLittleEndian(quint32(text.size()));
        frame.append(reinterpret_cast<const char*>(&token), 4);
        frame.append(reinterpret_cast<const char*>(&size), 4);
        frame.append(text);
        QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                                  Q_ARG(QByteArray, frame));
    };
    const auto wait = [](const std::function<bool()>& condition, int timeoutMs = 5000) {
        QElapsedTimer timer;
        timer.start();
        while (!condition() && timer.elapsed() < timeoutMs) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        return condition();
    };
    const QDir cache(materializedFileCacheRoot());
    const auto cacheItems = [&] {
        return cache.entryList({ QStringLiteral("item-*") }, QDir::Dirs | QDir::NoDotAndDotDot);
    };

    const int connections = server.connectionCount;
    const int requests = server.paths.size();
    sendOffer(offerJson({ file("disabled.txt", 5) }));
    // No request may ever start; give a stalled connection time to appear.
    wait([&] { return false; }, 500);
    ok &= check(server.connectionCount == connections && server.paths.size() == requests,
                "disabled file sync makes no HTTP request for a host offer", err);
    ok &= check(cacheItems().isEmpty(), "disabled file sync stages no download files", err);
    ok &= check(clipboard->text() == QStringLiteral("keep prior clipboard") &&
                    clipboard->mimeData()->urls().isEmpty() && changes == 0,
                "disabled file sync leaves the clipboard unchanged", err);

    // Text sync is unaffected by the file gate.
    sendText(QByteArray("text still syncs"));
    ok &= check(clipboard->text() == QStringLiteral("text still syncs"),
                "text clipboard sync works while file sync is disabled", err);

    // Re-enabling resumes the download path.
    sync.setFileClipboardSyncEnabled(true);
    sendOffer(offerJson({ file("enabled.txt", 5) }));
    ok &= check(wait([&] { return clipboard->mimeData()->urls().size() == 1; }),
                "re-enabled file sync downloads the host offer", err);
    const QList<QUrl> urls = clipboard->mimeData()->urls();
    if (!urls.isEmpty()) {
        QFile downloaded(urls.first().toLocalFile());
        ok &= check(downloaded.open(QIODevice::ReadOnly) && downloaded.readAll() == "hello",
                    "re-enabled download contains the offered bytes", err);
        downloaded.close();
        QDir cached(QFileInfo(urls.first().toLocalFile()).absolutePath());
        cached.cdUp();
        cached.removeRecursively();
    }
    sync.stop();
    clipboard->clear();
    return ok;
}
#endif

} // namespace

bool runFileOfferRegression(QTextStream& err)
{
    bool ok = true;

    // ---- Validation ----
    {
        FileOffer offer;
        const bool parsed =
            FileOffer::parse(offerJson({ file("a.txt", 5), file("dir", 0, true),
                                         file("dir/sub", 0, true), file("dir/sub/b.bin", 1000) }),
                             offer);
        ok &= check(parsed && offer.entries.size() == 4 && offer.totalSize == 1005 &&
                        offer.entries[3].path == u"dir\\sub\\b.bin" && offer.entries[1].dir &&
                        offer.entries[0].mtime == 1700000000 &&
                        offer.source == QStringLiteral("clipboard") && !offer.singleFileRoute,
                    "valid offer parses with Windows separators", err);
    }
    ok &= check(!parses(offerJson({ file("../a.txt", 1) })), "traversal rejected", err);
    ok &= check(!parses(offerJson({ file("dir", 0, true), file("dir/../../a", 1) })),
                "nested traversal rejected", err);
    ok &= check(!parses(offerJson({ file("a\\b.txt", 1) })), "backslash in a name rejected", err);
    ok &= check(!parses(offerJson({ file("C:/a.txt", 1) })), "drive letter rejected", err);
    ok &= check(!parses(offerJson({ file("/a.txt", 1) })), "absolute path rejected", err);
    ok &= check(!parses(offerJson({ file("CON.txt", 1) })), "reserved device name rejected", err);
    ok &=
        check(!parses(offerJson({ file("lpt1", 1) })), "reserved name in lower case rejected", err);
    ok &= check(!parses(offerJson({ file("a.", 1) })), "trailing dot rejected", err);
    ok &= check(!parses(offerJson({ file(QStringLiteral("COM\u00B9.txt"), 1) })),
                "superscript device name rejected", err);
    ok &= check(!parses(offerJson({ file(QStringLiteral("lpt\u00B3"), 1) })),
                "superscript device name in lower case rejected", err);
    ok &=
        check(!parses(offerJson({ file("dir/a.txt", 1) })), "file before its folder rejected", err);
    ok &= check(!parses(offerJson({ file("A.txt", 1), file("a.TXT", 1) })),
                "case-insensitive duplicate rejected", err);
    ok &= check(!parses(offerJson({ file("a.txt", -1) })), "negative size rejected", err);
    ok &= check(!parses(offerJson({ file("a.txt", 1.5) })), "fractional size rejected", err);
    ok &= check(!parses(offerJson({ file("d", 3, true) })), "folder with a size rejected", err);
    ok &= check(!parses(offerJson({ file(QString(260, 'x'), 1) })), "path over MAX_PATH rejected",
                err);
    ok &= check(parses(offerJson({ file(QString(259, 'x'), 1) })), "path at MAX_PATH - 1 accepted",
                err);
    ok &= check(!parses(offerJson({ file("a.txt", 1) }, QStringLiteral("../../x"))),
                "bad id rejected", err);
    ok &= check(!parses(offerJson({})), "empty offer rejected", err);
    ok &= check(!parses(offerJson({ file("a", 1) },
                                  QStringLiteral("0b5e3a8c-1d2f-4a6b-8c9d-0e1f2a3b4c5d"))),
                "a UUID is not an offer id", err);
    {
        // The first, single-file version: one file at /api/v1/file-transfer/<id>.
        FileOffer offer;
        const QByteArray single =
            QJsonDocument(QJsonObject{ { "id", kId },
                                       { "type", "file" },
                                       { "name", "report.pdf" },
                                       { "size", 42 },
                                       { "mime", "application/octet-stream" },
                                       { "download_url", "/api/v1/file-transfer/" + kId },
                                       { "expires_in", 600 } })
                .toJson(QJsonDocument::Compact);
        ok &= check(FileOffer::parse(single, offer) && offer.singleFileRoute &&
                        offer.entries.size() == 1 && offer.entries[0].path == u"report.pdf" &&
                        offer.entries[0].size == 42 && offer.source == QStringLiteral("send"),
                    "a single-file offer of the first version parses", err);
        QJsonObject other = QJsonDocument::fromJson(single).object();
        other.insert("download_url", "/elsewhere");
        ok &= check(!FileOffer::parse(QJsonDocument(other).toJson(), offer),
                    "a single-file offer pointing elsewhere is rejected", err);
        other = QJsonDocument::fromJson(single).object();
        other.insert("name", "../x");
        ok &= check(!FileOffer::parse(QJsonDocument(other).toJson(), offer),
                    "a single-file offer with a bad name is rejected", err);
        other = QJsonDocument::fromJson(single).object();
        other.insert("type", "folder");
        ok &= check(!FileOffer::parse(QJsonDocument(other).toJson(), offer),
                    "unknown type rejected", err);
    }
    ok &= check(!parses("[1]"), "non-object rejected", err);

    // ---- Files copied on this client ----
    ok &= runLocalFileOffers(err);
#ifdef Q_OS_MACOS
    ok &= runMacOutboundFileTransfer(err, false);
    ok &= runMacOutboundFileTransfer(err, true);
    ok &= runMacChatImageCopy(err);
#endif

    // ---- Downloads ----
    FileServer server;
    if (!check(!server.certificate.isNull() && !server.key.isNull() &&
                   server.listen(QHostAddress::LocalHost),
               "file server listening", err)) {
        return false;
    }
    QByteArray big(3 * 1024 * 1024 + 123, Qt::Uninitialized);
    for (int i = 0; i < big.size(); ++i) {
        big[i] = static_cast<char>((i * 131) & 0xFF);
    }
    server.files = { big, QByteArray("hello"), QByteArray() };

    ClipboardSyncHostContext host;
    host.address = QStringLiteral("127.0.0.1");
    host.httpsPort = server.serverPort();
    host.serverCertificate = server.certificate;

    FileOffer offer;
    FileOffer::parse(
        offerJson({ file("big.bin", big.size()), file("small.txt", 5), file("empty", 0) }), offer);
    {
        FileOfferDownloader source(host, offer);
        const ReadResult whole = readAll(source, 0);
        ok &= check(!whole.failed && whole.bytes == big, "whole file arrives intact", err);
        ok &= check(server.ranges.size() == 1 && server.ranges.value(0).isEmpty(),
                    "first read sends one request, without Range", err);

        const int requests = server.ranges.size();
        const ReadResult tail = readAll(source, 0, 1000000);
        ok &= check(!tail.failed && tail.bytes == big.mid(1000000), "resumed read gets the rest",
                    err);
        ok &=
            check(server.ranges.size() == requests + 1 && server.ranges.last() == "bytes=1000000-",
                  "resumed read asks for bytes=N-", err);

        const ReadResult tiny = readAll(source, 1, 0, 1);
        ok &= check(!tiny.failed && tiny.bytes == "hello", "one-byte reads", err);

        const int before = server.ranges.size();
        const ReadResult empty = readAll(source, 2);
        ok &= check(!empty.failed && empty.bytes.isEmpty() && server.ranges.size() == before + 1,
                    "empty file is validated through HTTPS", err);
    }
    {
        server.respond = [](int, const QByteArray&, qint64) {
            return QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nhel");
        };
        FileOfferDownloader source(host, offer);
        const ReadResult shortBody = readAll(source, 1);
        ok &= check(shortBody.failed && shortBody.failure == VirtualFiles::Failure::Network,
                    "a body shorter than the offer fails the read as a broken transfer", err);

        // Sunshine's answer names the cause the paste target shows.
        const std::pair<const char*, VirtualFiles::Failure> answers[] = {
            { "409 Conflict", VirtualFiles::Failure::Changed },
            { "410 Gone", VirtualFiles::Failure::Gone },
            { "404 Not Found", VirtualFiles::Failure::Gone },
            { "503 Service Unavailable", VirtualFiles::Failure::Other },
        };
        for (const auto& answer : answers) {
            const QByteArray status(answer.first);
            server.respond = [status](int, const QByteArray&, qint64) {
                return "HTTP/1.1 " + status + "\r\nContent-Length: 0\r\n\r\n";
            };
            const ReadResult failed = readAll(source, 1);
            ok &= check(failed.failed && failed.failure == answer.second,
                        "an HTTP error fails the read with its cause", err);
            const ReadResult emptyFailed = readAll(source, 2);
            ok &= check(emptyFailed.failed && emptyFailed.failure == answer.second,
                        "an HTTP error fails an empty file read", err);
        }

        server.respond = [](int, const QByteArray& body, qint64) {
            // Ignores the Range and sends the whole file with 200.
            return "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                   "\r\n\r\n" + body;
        };
        ok &= check(readAll(source, 0, 10).failed, "a resumed read answered with 200 fails", err);

        server.respond = [](int, const QByteArray& body, qint64 offset) {
            // A 206 of the right length, but the wrong range.
            const QByteArray part = body.left(body.size() - offset);
            return "HTTP/1.1 206 Partial Content\r\nContent-Length: " +
                   QByteArray::number(part.size()) + "\r\nContent-Range: bytes 0-" +
                   QByteArray::number(part.size() - 1) + "/" + QByteArray::number(body.size()) +
                   "\r\n\r\n" + part;
        };
        ok &= check(readAll(source, 0, 10).failed, "a resumed read of another range fails", err);

        server.respond = [](int, const QByteArray&, qint64) {
            // The five bytes, then more than the Content-Length said.
            return QByteArray("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhelloEXTRA");
        };
        const ReadResult extra = readAll(source, 1, 0, 1);
        ok &= check(extra.bytes.size() <= 5, "no more bytes than the file has", err);
        server.respond = nullptr;
    }
    {
        auto wrongHost = host;
        wrongHost.serverCertificate = QSslCertificate(fixture("other.pem"));
        FileOfferDownloader source(wrongHost, offer);
        const int before = server.ranges.size();
        ok &= check(readAll(source, 1).failed && server.ranges.size() == before,
                    "an unpaired server certificate gets no request", err);
    }
    {
        FileOfferDownloader source(host, offer);
        ok &= check(readAll(source, 7).failed, "an index outside the offer fails", err);
    }
    {
        FileOffer single;
        FileOffer::parse(
            QJsonDocument(QJsonObject{ { "id", kId },
                                       { "type", "file" },
                                       { "name", "big.bin" },
                                       { "size", static_cast<double>(big.size()) },
                                       { "download_url", "/api/v1/file-transfer/" + kId } })
                .toJson(),
            single);
        FileOfferDownloader source(host, single);
        const ReadResult whole = readAll(source, 0);
        ok &= check(!whole.failed && whole.bytes == big &&
                        server.paths.last() == "/api/v1/file-transfer/" + kId.toLatin1(),
                    "a single-file offer downloads from its own route", err);
    }
#ifdef Q_OS_MACOS
    // Exercise the real asynchronous clipboard integration with the offscreen
    // clipboard and loopback TLS server, without touching the user's pasteboard.
    {
        auto* clipboard = QGuiApplication::clipboard();
        server.files = { QByteArray("hello"), QByteArray("world") };
        server.respond = nullptr;
        clipboard->setText(QStringLiteral("before"));
        ClipboardSync sync(host);
        QList<QByteArray> outbound;
        QObject::connect(&sync, &ClipboardSync::outboundFrame,
                         [&outbound](const QByteArray& frame) { outbound.append(frame); });
        sync.start();
        auto incomingOffer = [&sync](const QByteArray& payload) {
            QByteArray frame;
            frame.append(char(1));
            frame.append(char(ClipboardSync::KIND_FILE_OFFER));
            const quint32 token = 0, size = qToLittleEndian(quint32(payload.size()));
            frame.append(reinterpret_cast<const char*>(&token), 4);
            frame.append(reinterpret_cast<const char*>(&size), 4);
            frame.append(payload);
            QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                                      Q_ARG(QByteArray, frame));
        };
        auto wait = [](const std::function<bool()>& condition) {
            QElapsedTimer clock;
            clock.start();
            while (!condition() && clock.elapsed() < 5000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                QThread::msleep(1);
            }
            return condition();
        };
        const auto both = offerJson({ file("one.txt", 5), file("two.txt", 5) });
        incomingOffer(both);
        ok &= check(wait([&] { return clipboard->mimeData()->urls().size() == 2; }),
                    "host files arrive on offscreen clipboard", err);
        const QList<QUrl> urls = clipboard->mimeData()->urls();
        if (urls.size() == 2) {
            QFile first(urls[0].toLocalFile()), second(urls[1].toLocalFile());
            ok &= check(first.open(QIODevice::ReadOnly) && second.open(QIODevice::ReadOnly) &&
                            first.readAll() == "hello" && second.readAll() == "world",
                        "both clipboard file URLs contain downloaded bytes", err);
            first.close();
            second.close();
            const QByteArray receipt = QByteArray::fromHex("01060000000040000000") + kId.toLatin1();
            ok &= check(outbound.size() == 1 && outbound.first() == receipt,
                        "host files produce only a receipt for the published offer", err);
            outbound.clear();
            const QByteArray text("new remote text");
            QByteArray frame;
            frame.append(char(1));
            frame.append(char(ClipboardSync::KIND_TEXT));
            const quint32 token = 0, size = qToLittleEndian(quint32(text.size()));
            frame.append(reinterpret_cast<const char*>(&token), 4);
            frame.append(reinterpret_cast<const char*>(&size), 4);
            frame.append(text);
            QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                                      Q_ARG(QByteArray, frame));
            ok &= check(clipboard->text() == QStringLiteral("new remote text"),
                        "new host text replaces its own files", err);
            QDir cached(QFileInfo(urls[0].toLocalFile()).absolutePath());
            cached.cdUp();
            cached.removeRecursively();
        }
        // Pause the TLS response until after the user has copied something
        // else, then wait for the cancelled download directory to disappear.
        server.holdResponses = true;
        incomingOffer(offerJson({ file("stale.txt", 5) }));
        ok &= check(wait([&] { return !server.heldResponses.isEmpty(); }),
                    "old download is in flight before local copy", err);
        const QDir cache(materializedFileCacheRoot());
        const auto pendingDirs =
            cache.entryList({ QStringLiteral("item-*") }, QDir::Dirs | QDir::NoDotAndDotDot);
        ok &= check(pendingDirs.size() == 1, "one active temporary download", err);
        clipboard->setText(QStringLiteral("new local copy"));
        ok &= check(wait([&] {
                        return cache
                            .entryList({ QStringLiteral("item-*") },
                                       QDir::Dirs | QDir::NoDotAndDotDot)
                            .isEmpty();
                    }),
                    "cancelled stalled download has finished and cleaned up", err);
        server.releaseResponses();
        ok &= check(clipboard->text() == QStringLiteral("new local copy"),
                    "local copy is not overwritten by completed old download", err);
        for (const auto& frame : outbound) {
            ok &= check(frame.size() >= 10 && frame[1] != ClipboardSync::KIND_FILE_RECEIVED,
                        "a cancelled download is not acknowledged", err);
        }
        // Queue two newer offers: only the most recent should be published.
        incomingOffer(offerJson({ file("intermediate.txt", 5) }));
        incomingOffer(offerJson({ file("latest.txt", 5) }));
        ok &= check(wait([&] {
                        const auto current = clipboard->mimeData()->urls();
                        return current.size() == 1 &&
                               current.first().toLocalFile().endsWith("/latest.txt");
                    }),
                    "latest queued offer wins after cancellation", err);
        const auto latest = clipboard->mimeData()->urls();
        clipboard->setText(QStringLiteral("done"));
        if (!latest.isEmpty()) {
            QDir cached(QFileInfo(latest.first().toLocalFile()).absolutePath());
            cached.cdUp();
            cached.removeRecursively();
        }
        // Simulate another process replacing the pasteboard immediately after
        // our file publication, before the engine can record its ownership.
        QTemporaryDir local;
        const QString localPath = local.filePath("local.txt");
        ok &= check(writeFile(localPath, "local"), "clipboard race fixture", err);
        replaceFilePasteboardOnWriteForTest(localPath);
        incomingOffer(offerJson({ file("remote.txt", 5) }));
        ok &= check(wait([&] {
                        return clipboard->mimeData()->urls() ==
                               QList<QUrl>{ QUrl::fromLocalFile(localPath) };
                    }),
                    "concurrent local file copy wins", err);
        const QByteArray text("remote text after local copy");
        QByteArray frame;
        frame.append(char(1));
        frame.append(char(ClipboardSync::KIND_TEXT));
        const quint32 token = 0, size = qToLittleEndian(quint32(text.size()));
        frame.append(reinterpret_cast<const char*>(&token), 4);
        frame.append(reinterpret_cast<const char*>(&size), 4);
        frame.append(text);
        QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                                  Q_ARG(QByteArray, frame));
        ok &= check(clipboard->mimeData()->urls() == QList<QUrl>{ QUrl::fromLocalFile(localPath) },
                    "inbound text preserves a concurrent local file copy", err);

        // Stopping must also clean staging files before returning, without
        // waiting for the server to release its stalled response.
        server.holdResponses = true;
        incomingOffer(offerJson({ file("stop.txt", 5) }));
        ok &= check(wait([&] { return !server.heldResponses.isEmpty(); }),
                    "download stalled before stop", err);
        const auto beforeStop =
            cache.entryList({ QStringLiteral("item-*") }, QDir::Dirs | QDir::NoDotAndDotDot);
        sync.stop();
        const auto afterStop =
            cache.entryList({ QStringLiteral("item-*") }, QDir::Dirs | QDir::NoDotAndDotDot);
        ok &= check(beforeStop.size() == afterStop.size() + 1,
                    "stop joins and removes the stalled staging directory", err);
        server.releaseResponses();
        for (const QString& dir : afterStop) {
            QDir(cache.filePath(dir)).removeRecursively();
        }
    }
    ok &= runMacInboundFailures(server, host, err);
    ok &= runMacDisabledFileSync(server, host, err);
#endif
    return ok;
}
