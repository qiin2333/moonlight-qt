#include "streaming/clipboardsync.h"
#include "streaming/clipboardipc.h"
#include "streaming/filetransfer/fileoffer.h"

#include <QBuffer>
#include <QClipboard>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTcpServer>
#include <QDir>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QtEndian>

#include <atomic>

#ifdef Q_OS_WIN
#include "streaming/filetransfer/virtualfileclipboard_win.h"

#include <ole2.h>
#include <shlobj.h>
#include <windows.h>
#endif

namespace {
bool check(bool value, const char* name, QTextStream& err)
{
    if (!value)
        err << "FAIL: " << name << '\n';
    return value;
}
QByteArray fixture(const char* name)
{
    QFile file(QStringLiteral(":/clipboard-test/") + QString::fromLatin1(name));
    if (!file.open(QIODevice::ReadOnly))
        return QByteArray();
    return file.readAll();
}
QByteArray wire(int kind, quint32 token, const QByteArray& payload)
{
    QByteArray result;
    result.append(char(1));
    result.append(char(kind));
    const quint32 t = qToLittleEndian(token), size = qToLittleEndian(quint32(payload.size()));
    result.append(reinterpret_cast<const char*>(&t), 4);
    result.append(reinterpret_cast<const char*>(&size), 4);
    return result + payload;
}

class CountingMimeData : public QMimeData
{
public:
    mutable int customRetrievals = 0;

    QStringList formats() const override
    {
        QStringList result = QMimeData::formats();
        result.append(QStringLiteral("application/x-lazy-provider"));
        return result;
    }

protected:
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QVariant retrieveData(const QString& mimeType, QMetaType preferredType) const override
#else
    QVariant retrieveData(const QString& mimeType, QVariant::Type preferredType) const override
#endif
    {
        if (mimeType == QStringLiteral("application/x-lazy-provider")) {
            ++customRetrievals;
            Q_UNUSED(preferredType);
            return QVariant::fromValue(QByteArrayLiteral("provider-data"));
        }
        return QMimeData::retrieveData(mimeType, preferredType);
    }
};

void incoming(ClipboardSync& sync, int kind, quint32 token, const QByteArray& payload)
{
    QMetaObject::invokeMethod(&sync, "onIncomingFrame", Qt::DirectConnection,
                              Q_ARG(QByteArray, wire(kind, token, payload)));
}
QByteArray ref(const char* id, int size)
{
    return QJsonDocument(QJsonObject{ { "id", QString::fromLatin1(id) },
                                      { "mime", "text/plain" },
                                      { "size", size } })
        .toJson(QJsonDocument::Compact);
}
#ifdef Q_OS_WIN
// File descriptors on the native clipboard now, or -1 when it holds none.
int nativeFileDescriptors()
{
    IDataObject* clip = nullptr;
    if (FAILED(OleGetClipboard(&clip)) || clip == nullptr)
        return -1;
    FORMATETC fd = { static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"FileGroupDescriptorW")),
                     nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium = {};
    int count = -1;
    if (SUCCEEDED(clip->GetData(&fd, &medium))) {
        if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal != nullptr) {
            if (auto* group = static_cast<FILEGROUPDESCRIPTORW*>(GlobalLock(medium.hGlobal))) {
                count = static_cast<int>(group->cItems);
                GlobalUnlock(medium.hGlobal);
            }
        }
        ReleaseStgMedium(&medium);
    }
    clip->Release();
    return count;
}
#endif
bool waitFor(const std::function<bool()>& condition)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    return condition();
}

// Only loopback test traffic. The checked-in key is a public test fixture.
class BlobServer : public QTcpServer
{
public:
    QSslCertificate certificate{ fixture("server.pem") };
    QSslKey key{ fixture("server-key.pem"), QSsl::Rsa };
    QList<QPointer<QSslSocket>> requests;
    QList<QByteArray> requestPaths;
    void answer(int index, const QByteArray& body, int declaredSize = -1)
    {
        if (index < 0 || index >= requests.size() || requests[index].isNull() ||
            requests[index]->state() != QAbstractSocket::ConnectedState)
            return;
        auto socket = requests[index];
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " +
                      QByteArray::number(declaredSize < 0 ? body.size() : declaredSize) +
                      "\r\n\r\n" + body);
        socket->flush();
    }
    void answerChunked(int index, const QByteArray& body)
    {
        if (index >= requests.size() || requests[index].isNull())
            return;
        requests[index]->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n" +
                               QByteArray::number(body.size(), 16) + "\r\n" + body +
                               "\r\n0\r\n\r\n");
        requests[index]->flush();
    }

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
            *buffer += socket->readAll();
            const int end = buffer->indexOf("\r\n\r\n");
            if (end < 0)
                return;
            int contentLength = 0;
            for (auto line : buffer->left(end).split('\n')) {
                if (line.toLower().startsWith("content-length:")) {
                    contentLength = line.mid(line.indexOf(':') + 1).trimmed().toInt();
                }
            }
            if (buffer->size() < end + 4 + contentLength)
                return;
            const auto requestLine = buffer->left(buffer->indexOf('\n')).split(' ');
            requestPaths.append(requestLine.value(1));
            buffer->remove(0, end + 4 + contentLength);
            requests.append(socket);
        });
        socket->startServerEncryption();
    }
};
}

class ClipboardSyncTest
{
public:
    static bool run(QTextStream& err)
    {
        bool ok = true;
        auto* cb = QGuiApplication::clipboard();
        QImage image(2, 2, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
#ifndef Q_OS_MACOS
        {
            auto* provider = new CountingMimeData;
            provider->setText("snapshot-text");
            cb->setMimeData(provider);

            ClipboardBridge bridge;
            QMimeData* snapshot = bridge.cloneClipboard();
            ok &= check(snapshot != nullptr && snapshot->text() == "snapshot-text" &&
                            !snapshot->formats().contains("application/x-lazy-provider") &&
                            provider->customRetrievals == 0,
                        "clipboard bridge must ignore unconsumed provider formats", err);
            delete snapshot;
        }
        {
            ClipboardBridge bridge;
            cb->setText("initial");
            ok &= check(!bridge.hasFileReferences(), "initial clipboard permits a write", err);

            // A file copy can land between the worker's check and the GUI write.
            auto* files = new QMimeData;
            files->setData("text/uri-list", "https://example.com/\r\nfile:///tmp/report.txt\r\n");
            cb->setMimeData(files);
            ok &= check(bridge.writeClipboard("inbound", image, png) && cb->mimeData() == files,
                        "the final clipboard guard must preserve local files", err);

            auto* web = new QMimeData;
            web->setData("text/uri-list", "https://example.com/image.png\r\n");
            cb->setMimeData(web);
            ok &= check(bridge.writeClipboard("inbound", QImage(), {}) && cb->text() == "inbound",
                        "a remote URI must not block inbound clipboard writes", err);
        }
        {
            cb->clear();
            auto* sync = new ClipboardSync;
            QThread worker;
            sync->moveToThread(&worker);

            std::atomic_bool started = false;
            std::atomic_bool stopped = false;
            std::atomic_bool destroyed = false;
            QList<QByteArray> sent;
            QObject receiver;
            QObject::connect(sync, &ClipboardSync::outboundFrame, &receiver,
                             [&](const QByteArray& frame) { sent.append(frame); });
            QObject::connect(sync, &QObject::destroyed, &receiver, [&] { destroyed = true; });

            worker.start();
            QMetaObject::invokeMethod(
                sync,
                [sync, &started] {
                    sync->start();
                    started = true;
                },
                Qt::QueuedConnection);
            ok &= check(waitFor([&] { return started.load(); }), "worker clipboard engine starts",
                        err);

            const QByteArray inbound = wire(ClipboardSync::KIND_TEXT, 0, "worker-inbound");
            sync->handleIncomingFrame(inbound.constData(), inbound.size());
            ok &= check(waitFor([&] { return cb->text() == "worker-inbound"; }),
                        "worker inbound clipboard write reaches the GUI thread", err);

            cb->setText("worker-outbound");
            ok &= check(waitFor([&] { return sent.size() == 1; }) &&
                            sent.first().mid(10) == "worker-outbound",
                        "GUI clipboard changes reach the worker engine", err);

            QMetaObject::invokeMethod(
                sync,
                [sync, &stopped] {
                    sync->stop();
                    stopped = true;
                    sync->deleteLater();
                },
                Qt::QueuedConnection);
            ok &= check(waitFor([&] { return stopped.load() && destroyed.load(); }),
                        "worker clipboard engine stops without a teardown deadlock", err);
            worker.quit();
            ok &= check(worker.wait(2000), "worker clipboard thread exits", err);
        }
        {
            cb->setText("baseline");
            ClipboardSync sync;
            sync.start();
            incoming(sync, 1, 42, "remote-text");
            ok &= check(cb->text() == "remote-text", "nonzero token text applies immediately", err);
            incoming(sync, 2, 42, png);
            ok &= check(cb->text() == "remote-text" && cb->mimeData()->hasImage(),
                        "compound inbound retains both flavors", err);
            incoming(sync, 1, 0, "newer");
            incoming(sync, 2, 42, png);
            ok &= check(cb->text() == "newer" && !cb->mimeData()->hasImage(),
                        "retired burst cannot overwrite newer clipboard", err);
            incoming(sync, 2, 43, png);
            incoming(sync, 1, 43, "late-text");
            ok &= check(cb->text() == "late-text" && cb->mimeData()->hasImage(),
                        "reverse flavor order aggregates", err);
        }
        {
            cb->clear();
            ClipboardSync sync;
            QList<QByteArray> sent;
            QObject::connect(&sync, &ClipboardSync::outboundFrame,
                             [&](QByteArray b) { sent.append(b); });
            sync.start();
            cb->setText("A");
            cb->setText("B");
            cb->setText("A");
            ok &= check(sent.size() == 3, "A B A must send three updates", err);
            QMetaObject::invokeMethod(&sync, "onLocalClipboardChanged", Qt::DirectConnection);
            ok &= check(sent.size() == 3, "duplicate notification suppressed", err);
            incoming(sync, 1, 0, "host");
            QMetaObject::invokeMethod(&sync, "onLocalClipboardChanged", Qt::DirectConnection);
            ok &= check(sent.size() == 3, "inbound clipboard does not echo", err);
        }
        {
            cb->clear();
            ClipboardSync sync;
            QList<QByteArray> sent;
            QObject::connect(&sync, &ClipboardSync::outboundFrame,
                             [&](QByteArray b) { sent.append(b); });
            sync.start();
            for (const auto& text :
                 { QByteArray("caption1"), QByteArray("caption2"), QByteArray(60000, 'x') }) {
                auto* mime = new QMimeData;
                mime->setText(QString::fromUtf8(text));
                mime->setData("image/png", png);
                cb->setMimeData(mime);
            }
            ok &=
                check(sent.size() == 6 && sent[4][1] == 1 && sent[5][1] == 2,
                      "same image new caption and 60000 byte text preserve full inline burst", err);
            if (sent.size() == 6) {
                const auto token = qFromLittleEndian<quint32>(
                    reinterpret_cast<const uchar*>(sent[4].constData() + 2));
                incoming(sync, 1, token, QByteArray(60000, 'x'));
                ok &= check(cb->mimeData()->data("image/png") == png,
                            "echoed compound text must not replace local image", err);
            }
        }
        {
            QTemporaryDir dir;
            const QString path = dir.filePath("private.png");
            image.save(path);
            cb->clear();
            ClipboardSync sync;
            QList<QByteArray> sent;
            QList<QByteArray> offers; // file offers (kind 4): names and sizes only
            QObject::connect(&sync, &ClipboardSync::outboundFrame, [&](QByteArray b) {
                (b.size() > 1 && b[1] == ClipboardSync::KIND_FILE_OFFER ? offers : sent).append(b);
            });
            sync.start();
            auto* file = new QMimeData;
            file->setUrls({ QUrl::fromLocalFile(path) });
            cb->setMimeData(file);
            ok &= check(sent.isEmpty(), "file URL cannot upload image file", err);
#ifdef Q_OS_WIN
            // Windows offers copied files to the host; the offer names the
            // file but never carries its local path.
            ok &= check(offers.size() == 1 && offers[0].contains("private.png") &&
                            !offers[0].contains(dir.path().toUtf8()) &&
                            !offers[0].contains(QDir::toNativeSeparators(dir.path()).toUtf8()),
                        "a copied file is offered by name only", err);
            // Text copied in between makes the same files a new copy, offered again.
            auto* between = new QMimeData;
            between->setText(QStringLiteral("between"));
            cb->setMimeData(between);
            auto* again = new QMimeData;
            again->setUrls({ QUrl::fromLocalFile(path) });
            cb->setMimeData(again);
            ok &= check(offers.size() == 2,
                        "the same files copied again after text are offered again", err);
            sent.clear();
            offers.clear();
#else
            ok &= check(offers.isEmpty(), "files are offered on Windows only", err);
#endif
            auto* html = new QMimeData;
            html->setHtml("<img src='" + QUrl::fromLocalFile(path).toString() + "'>");
            cb->setMimeData(html);
            ok &= check(sent.isEmpty(), "HTML cannot read local image file", err);
            auto* chat = new QMimeData;
            chat->setUrls({ QUrl::fromLocalFile(path) });
            chat->setData("image/png", png);
            chat->setText(path);
            cb->setMimeData(chat);
            ok &= check(sent.size() == 1 && sent[0][1] == 2,
                        "attached chat bitmap syncs without leaking path", err);
            auto* shell = new QMimeData;
            shell->setData("Shell IDList Array", "file");
            shell->setData("image/png", png);
            cb->setMimeData(shell);
            ok &= check(sent.size() == 1, "shell icon cannot bypass file protection", err);
        }
        {
            // A BMP header with excessive dimensions must fail before pixel allocation.
            QByteArray bmp(54, '\0');
            bmp[0] = 'B';
            bmp[1] = 'M';
            qToLittleEndian<quint32>(54, reinterpret_cast<uchar*>(bmp.data() + 2));
            qToLittleEndian<quint32>(54, reinterpret_cast<uchar*>(bmp.data() + 10));
            qToLittleEndian<quint32>(40, reinterpret_cast<uchar*>(bmp.data() + 14));
            qToLittleEndian<quint32>(100000, reinterpret_cast<uchar*>(bmp.data() + 18));
            qToLittleEndian<quint32>(100000, reinterpret_cast<uchar*>(bmp.data() + 22));
            bmp[26] = 1;
            bmp[28] = 24;
            QImage decoded;
            ok &= check(!ClipboardSync::decodeImage(bmp, decoded),
                        "oversized image header rejected", err);
        }
#endif
#ifdef Q_OS_MACOS
        {
            // Exercise file URL extraction and the offer directly without
            // reading or changing the user's native macOS pasteboard.
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("report.txt"));
            QFile file(path);
            const bool written = file.open(QIODevice::WriteOnly) && file.write("contents") == 8;
            file.close();
            ok &= check(written, "macOS copied-file fixture created", err);
            ClipboardSync sync;
            QList<QByteArray> sent;
            QObject::connect(&sync, &ClipboardSync::outboundFrame,
                             [&](QByteArray b) { sent.append(b); });
            QMimeData copied;
            copied.setUrls(
                { QUrl::fromLocalFile(path), QUrl(QStringLiteral("https://example.com/")) });
            const QStringList paths = sync.localFilePaths(&copied);
            ok &= check(paths == QStringList{ path }, "macOS extracts only local file URLs", err);
            ok &= check(sync.offerLocalFiles(paths), "macOS creates a copied-file offer", err);
            ok &=
                check(sent.size() == 1 && sent[0][1] == ClipboardSync::KIND_FILE_OFFER &&
                          sent[0].contains("report.txt") && !sent[0].contains(dir.path().toUtf8()),
                      "macOS offers copied files without exposing their local path", err);
            if (sent.size() == 1) {
                FileOffer offer;
                const bool parsed = FileOffer::parse(sent[0].mid(10), offer);
                ok &= check(parsed, "macOS file offer parses", err);
                if (parsed) {
                    const auto chunk = sync.m_LocalFileOffers->read(offer.id, 0, 0, 8);
                    ok &= check(chunk.error.isEmpty() && chunk.bytes == "contents",
                                "macOS copied file can be read on demand", err);
                }
            }
            ok &= check(sync.isRepeatedFileCopy(paths),
                        "duplicate macOS file announcement suppressed", err);
            QMimeData chat;
            chat.setUrls({ QUrl::fromLocalFile(path) });
            chat.setData("image/png", png);
            QByteArray extracted;
            ok &= check(sync.extractClipboardPng(&chat, extracted, nullptr) && extracted == png,
                        "macOS chat image with a file URL remains transferable", err);
        }
#endif
        {
            ClipboardSync sync;
            QByteArray frame;
            ok &= check(
                sync.encodeFrame(1, 1, QByteArray(ClipboardSync::MAX_INLINE_PAYLOAD, 'x'), frame) &&
                    frame.size() + 24 <= 65535,
                "inline frame fits encrypted control length", err);
            ok &= check(!sync.encodeFrame(
                            1, 1, QByteArray(ClipboardSync::MAX_INLINE_PAYLOAD + 1, 'x'), frame),
                        "inline frame cannot overflow encrypted control length", err);
        }
        {
            QByteArray aggregate;
            const QByteArray line = ClipboardIpc::encodeLocalFrame(1, QByteArray(60000, 'x'));
            for (int i = 0; i < 20; ++i)
                aggregate += line + '\n';
            QString error;
            QByteArray next;
            int lines = 0;
            while (ClipboardIpc::takeLine(aggregate, next, error))
                ++lines;
            ok &= check(lines == 20 && error.isEmpty(),
                        "multiple legal IPC lines may exceed one MiB in aggregate", err);
            aggregate.fill('x', ClipboardIpc::MAX_LINE_BYTES + 1);
            ok &= check(!ClipboardIpc::takeLine(aggregate, next, error) && !error.isEmpty(),
                        "oversized partial IPC line rejected", err);
            ClipboardIpc::Message message;
            ok &=
                check(ClipboardIpc::decodeLine(ClipboardIpc::encodePong(99), message, error) &&
                          message.type == ClipboardIpc::MessageType::Pong && message.sequence == 99,
                      "heartbeat protocol roundtrip", err);
            // The macOS file-sync flag roundtrips through the configure message.
            ClipboardIpc::HostConfig fileConfig;
            fileConfig.fileSyncEnabled = false;
            ok &= check(ClipboardIpc::decodeLine(ClipboardIpc::encodeConfigure(7, fileConfig),
                                                 message, error) &&
                            message.type == ClipboardIpc::MessageType::Configure &&
                            !message.config.fileSyncEnabled,
                        "disabled file sync flag survives the IPC roundtrip", err);
            // An older peer sends no such key: the default must stay enabled.
            const QByteArray legacyConfigure =
                "{\"version\":1,\"type\":\"configure\",\"sequence\":8,\"host\":"
                "{\"address\":\"127.0.0.1\",\"httpsPort\":47984,\"serverCertPem\":\"\","
                "\"clientCertPem\":\"\",\"clientKeyPem\":\"\"}}";
            ok &= check(ClipboardIpc::decodeLine(legacyConfigure, message, error) &&
                            message.config.fileSyncEnabled,
                        "a configure message without the flag keeps file sync enabled", err);
        }
        BlobServer server;
        if (!check(QSslSocket::supportsSsl() && !server.certificate.isNull() &&
                       !server.key.isNull() && server.listen(QHostAddress::LocalHost),
                   "loopback TLS fixture starts", err))
            return false;
        ClipboardSyncHostContext host;
        host.address = "127.0.0.1";
        host.httpsPort = server.serverPort();
        host.serverCertificate = server.certificate;
        {
            cb->setText("network baseline");
            ClipboardSync sync(host);
            sync.start();
            incoming(sync, 3, 0, ref("first", 6));
            ok &= check(waitFor([&] { return server.requests.size() == 1; }),
                        "paired TLS GET reaches server", err);
            server.answer(0, "remote");
            ok &= check(waitFor([&] { return cb->text() == "remote"; }), "valid blob applied", err);
            incoming(sync, 3, 0, ref("stale", 3));
            ok &= check(waitFor([&] { return server.requests.size() == 2; }),
                        "pending stale GET started", err);
            incoming(sync, 1, 0, "newer text");
            server.answer(1, "old");
            QCoreApplication::processEvents();
            ok &= check(sync.m_BlobReplies.isEmpty() && cb->text() == "newer text",
                        "new frame cancels stale download", err);
            incoming(sync, 3, 0, ref("oversize", 4));
            ok &= check(waitFor([&] { return server.requests.size() == 3; }), "limit GET started",
                        err);
            server.answer(2, "", 100000);
            ok &= check(waitFor([&] { return sync.m_BlobReplies.isEmpty(); }) &&
                            cb->text() == "newer text",
                        "oversize response aborted at headers", err);
            incoming(sync, 3, 0, ref("stop", 3));
            ok &= check(waitFor([&] { return server.requests.size() == 4; }), "stop GET started",
                        err);
            sync.stop();
            server.answer(3, "old");
            QCoreApplication::processEvents();
            ok &= check(sync.m_BlobReplies.isEmpty() && cb->text() == "newer text",
                        "stop cancels pending network callbacks", err);
        }
        {
            // PR #350 review: with file sync disabled, a dropped file-offer
            // REF must not cancel an in-flight text download. The gate sits
            // before the shared token transition, so the pending blob reply
            // keeps its revision and still reaches the clipboard.
            cb->setText("network baseline");
            ClipboardSync sync(host);
            sync.setFileClipboardSyncEnabled(false);
            sync.start();
            incoming(sync, 3, 0, ref("pending-text", 8));
            ok &= check(waitFor([&] { return server.requests.size() == 5; }),
                        "pending text GET started", err);
            const QByteArray fileOfferRef =
                QJsonDocument(QJsonObject{ { "id", "file-offer" },
                                           { "mime", ClipboardSync::FILE_OFFER_MIME },
                                           { "size", 64 } })
                    .toJson(QJsonDocument::Compact);
            incoming(sync, 3, 77, fileOfferRef);
            QCoreApplication::processEvents();
            ok &= check(server.requests.size() == 5, "disabled file-offer REF starts no download",
                        err);
            server.answer(4, "survived");
            ok &= check(waitFor([&] { return cb->text() == "survived"; }),
                        "text blob applied despite interleaved disabled file offer", err);
            sync.stop();
        }
        {
            // A host file offer too long for one control message comes as a REF
            // (1200 one-byte files: about 80 kB of offer JSON).
            const auto bulkOffer = [](QChar fill) {
                QJsonArray files;
                files.append(QJsonObject{
                    { "path", "bulk" }, { "size", 0 }, { "dir", true }, { "mtime", 0 } });
                for (int i = 0; i < 1200; ++i) {
                    files.append(QJsonObject{
                        { "path", QStringLiteral("bulk/f%1.txt").arg(i, 4, 10, QLatin1Char('0')) },
                        { "size", 1 },
                        { "dir", false },
                        { "mtime", 1790000000 } });
                }
                return QJsonDocument(QJsonObject{ { "version", 2 },
                                                  { "id", QString(64, fill) },
                                                  { "type", "files" },
                                                  { "source", "clipboard" },
                                                  { "total_size", 1200 },
                                                  { "files", files } })
                    .toJson(QJsonDocument::Compact);
            };
            const auto offerRef = [](const char* id, qint64 size) {
                return QJsonDocument(
                           QJsonObject{ { "id", QString::fromLatin1(id) },
                                        { "mime", QLatin1String(ClipboardSync::FILE_OFFER_MIME) },
                                        { "size", size } })
                    .toJson(QJsonDocument::Compact);
            };
#ifdef Q_OS_WIN
            // The offscreen platform does not start OLE; the virtual files need it.
            const bool ole = SUCCEEDED(OleInitialize(nullptr));
            ok &= check(ole, "OLE starts for the native file clipboard", err);
#endif
            cb->setText("before files");
            ClipboardSync sync(host);
            sync.start();
            const QChar fills[] = { 'a', 'b' };
            const quint32 tokens[] = { 0, 77 };
            for (int i = 0; i < 2; ++i) {
                const QByteArray json = bulkOffer(fills[i]);
                ok &= check(json.size() > ClipboardSync::MAX_PAYLOAD,
                            "the bulk offer does not fit one control message", err);
                const int start = server.requests.size();
                incoming(sync, 3, tokens[i], offerRef("offer", json.size()));
                int index = -1;
                ok &= check(waitFor([&] {
                                index = server.requestPaths.indexOf("/api/v1/clipboard/blob/offer",
                                                                    start);
                                return index >= 0;
                            }),
                            tokens[i] ? "file offer REF with a token is fetched"
                                      : "file offer REF without a token is fetched",
                            err);
                server.answer(index, json);
                ok &= check(
                    waitFor([&] { return sync.m_LastInboundOfferId == QString(64, fills[i]); }) &&
                        sync.m_PendingBursts.isEmpty(),
                    tokens[i] ? "file offer REF with a token is applied as files"
                              : "file offer REF without a token is applied as files",
                    err);
#ifdef Q_OS_WIN
                ok &=
                    check(VirtualFileClipboard::ownsClipboard() && nativeFileDescriptors() == 1201,
                          "the offer's 1201 entries are on the native clipboard", err);
#else
                // Elsewhere the offer is only logged; it is never pasted as text.
                ok &= check(cb->text() == "before files", "file offer REF is not applied as text",
                            err);
#endif
            }
#ifdef Q_OS_WIN
            {
                // The notification of our own virtual-file write carries file
                // formats; it is no local copy and must not abort the next offer.
                const QByteArray json = bulkOffer('d');
                const int index = server.requests.size();
                incoming(sync, 3, 79, offerRef("next-offer", json.size()));
                ok &= check(waitFor([&] { return server.requests.size() > index; }),
                            "next file offer GET started", err);
                auto* own = new QMimeData;
                own->setData(QStringLiteral("FileGroupDescriptorW"), QByteArray(4, '\0'));
                cb->setMimeData(own);
                QMetaObject::invokeMethod(&sync, "onLocalClipboardChanged", Qt::DirectConnection);
                ok &= check(!sync.m_BlobReplies.isEmpty(),
                            "our own file write does not abort a download", err);
                server.answer(index, json);
                ok &= check(waitFor([&] { return sync.m_LastInboundOfferId == QString(64, 'd'); }),
                            "the next offer still applies after our own file write", err);
                // Plain text again for the case below (the same-thread harness has no
                // bridge to tell our virtual files from a local file copy).
                cb->setText("before files");
            }
#endif
            const int start = server.requests.size();
            incoming(sync, 3, 78, offerRef("stale-offer", bulkOffer('c').size()));
            int index = -1;
            ok &= check(waitFor([&] {
                            index = server.requestPaths.indexOf(
                                "/api/v1/clipboard/blob/stale-offer", start);
                            return index >= 0;
                        }),
                        "pending file offer GET started", err);
            incoming(sync, 1, 0, "newer than the files");
            server.answer(index, bulkOffer('c'));
            QCoreApplication::processEvents();
            ok &= check(sync.m_BlobReplies.isEmpty() && !sync.m_LastInboundOfferId.endsWith('c') &&
                            cb->text() == "newer than the files",
                        "a newer clipboard change discards a file offer still downloading", err);
#ifdef Q_OS_WIN
            sync.stop();
            VirtualFileClipboard::clearIfOwned();
            if (ole)
                OleUninitialize();
#endif
        }
        {
            cb->clear();
            ClipboardSync sync(host);
            QList<QByteArray> sent;
            QObject::connect(&sync, &ClipboardSync::outboundFrame,
                             [&](QByteArray b) { sent.append(b); });
            sync.start();
            const int index = server.requests.size();
            cb->setText(QString(60000, 'x'));
            ok &= check(waitFor([&] { return server.requests.size() > index; }),
                        "large clipboard POST started", err);
            cb->setText("new upload");
            server.answer(index, "{\"id\":\"late\"}");
            QCoreApplication::processEvents();
            ok &= check(sent.size() == 1 && sent[0][1] == 1 && sync.m_BlobReplies.isEmpty(),
                        "new clipboard cancels stale upload REF", err);
        }
        {
            cb->setText("keep");
            ClipboardSync sync(host);
            sync.start();
            int index = server.requests.size();
            incoming(sync, 3, 0, ref("chunked", 4));
            ok &= check(waitFor([&] { return server.requests.size() > index; }),
                        "chunked GET started", err);
            incoming(sync, 3, 0, "invalid JSON");
            ok &= check(!sync.m_BlobReplies.isEmpty(),
                        "malformed REF does not cancel valid transfer", err);
            server.answerChunked(index, "12345678");
            ok &=
                check(waitFor([&] { return sync.m_BlobReplies.isEmpty(); }) && cb->text() == "keep",
                      "streamed body is bounded without Content-Length", err);
            index = server.requests.size();
            incoming(sync, 3, 0, ref("reconfigure", 3));
            ok &= check(waitFor([&] { return server.requests.size() > index; }),
                        "reconfigure GET started", err);
            sync.setHostContext(host);
            server.answer(index, "old");
            QCoreApplication::processEvents();
            ok &= check(sync.m_BlobReplies.isEmpty() && cb->text() == "keep",
                        "reconfigure same host cancels prior generation", err);
        }
        for (const bool trustFixture : { true, false }) {
            const QSslConfiguration previous = QSslConfiguration::defaultConfiguration();
            auto trusted = previous;
            trusted.setCaCertificates(
                { trustFixture ? server.certificate : QSslCertificate(fixture("other.pem")) });
            QSslConfiguration::setDefaultConfiguration(trusted);
            auto wrongHost = host;
            wrongHost.serverCertificate = QSslCertificate(fixture("other.pem"));
            ClipboardSync sync(wrongHost);
            sync.start();
            int sslErrors = 0, ignoredFixtureErrors = 0, encrypted = 0;
            // Some TLS backends do not accept a test CA added to the Qt
            // configuration. Simulate trust only for this exact fixture so
            // the encrypted signal still exercises the paired-pin check.
            QObject::connect(sync.nam(), &QNetworkAccessManager::sslErrors,
                             [&](QNetworkReply* reply, const QList<QSslError>& errors) {
                                 ++sslErrors;
                                 if (reply->sslConfiguration().peerCertificate() ==
                                     server.certificate) {
                                     ++ignoredFixtureErrors;
                                     reply->ignoreSslErrors(errors);
                                 }
                             });
            QObject::connect(sync.nam(), &QNetworkAccessManager::encrypted, [&] { ++encrypted; });
            const int count = server.requests.size();
            cb->setText(QString(60000, 'z'));
            ok &= check(waitFor([&] { return sync.m_BlobReplies.isEmpty(); }),
                        "wrong paired certificate rejected", err);
            ok &= check(sslErrors == ignoredFixtureErrors && encrypted == 1 &&
                            server.requests.size() == count,
                        "accepted but unpaired certificate receives no HTTP clipboard body", err);
            if (!trustFixture) {
                ok &= check(sslErrors > 0,
                            "fixture-only TLS override exercises the untrusted backend path", err);
            }
            QSslConfiguration::setDefaultConfiguration(previous);
        }
        return ok;
    }
};

bool runClipboardRegression(QTextStream& err)
{
    return ClipboardSyncTest::run(err);
}
