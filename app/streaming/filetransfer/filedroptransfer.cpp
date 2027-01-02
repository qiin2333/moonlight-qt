#include "filedroptransfer.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <QUuid>

namespace {
QString randomId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove('-');
}
}

FileDropTransfer::FileDropTransfer(QNetworkAccessManager* network,
                                   const ClipboardSyncHostContext& host, LocalFileOffers& clipboard,
                                   std::function<void(QByteArray)> notify)
    : m_Network(network), m_Host(host), m_Clipboard(clipboard), m_Notify(std::move(notify))
{
    m_Timer.setSingleShot(true);
    connect(&m_Timer, &QTimer::timeout, this, [this] {
        request(m_Job.isEmpty() ? Operation::Create
                                : (m_Cancel ? Operation::Cancel : Operation::Status));
    });
}

FileDropTransfer::~FileDropTransfer()
{
    if (m_Request) {
        m_Request->disconnect(this);
        m_Request->abort();
        m_Request->deleteLater();
    }
    stopReading();
}

void FileDropTransfer::stopReading()
{
    m_Offer.clear();
    for (auto& item : m_Items)
        item.dropLock.reset();
    for (auto reply : m_Uploads)
        if (reply && reply->isRunning())
            reply->abort();
    m_Uploads.clear();
}

void FileDropTransfer::trackUpload(QNetworkReply* reply)
{
    for (int i = m_Uploads.size() - 1; i >= 0; --i)
        if (!m_Uploads[i] || !m_Uploads[i]->isRunning())
            m_Uploads.removeAt(i);
    m_Uploads.append(reply);
}

LocalFileOffers::Chunk FileDropTransfer::read(const FilePull& pull)
{
    if (!m_Busy || m_Cancel || !owns(pull.id) || pull.index < 0 || pull.index >= m_Items.size() ||
        m_Sent[pull.index] != pull.offset || pull.length > 1024 * 1024 || pull.index < m_LastIndex)
        return { {}, "range" };
    m_LastIndex = int(pull.index);
    auto chunk = LocalFileOffers::readDrop(m_Items[m_LastIndex], pull.offset, pull.length);
    if (chunk.error.isEmpty())
        m_Sent[m_LastIndex] += chunk.bytes.size();
    return chunk;
}

void FileDropTransfer::publish(const QString& state, const QString& reason)
{
    m_Notify(QJsonDocument(QJsonObject{ { "state", state },
                                        { "reason", reason },
                                        { "destination", m_Destination },
                                        { "items", m_Status } })
                 .toJson(QJsonDocument::Compact));
}

void FileDropTransfer::command(const QByteArray& data)
{
    const auto cmd = QJsonDocument::fromJson(data).object();
    const QString op = cmd.value("op").toString();
    if (op == "cancel" && m_Busy) {
        m_Cancel = true;
        stopReading();
        if (!m_Request)
            m_Timer.start(0);
        return;
    }
    if (m_Busy)
        return;
    if (op == "probe") {
        if (!m_Request)
            request(Operation::Capability);
        return;
    }
    if (op != "send" && op != "retry")
        return;
    m_Retry = -1;
    if (op == "retry") {
        m_Retry = cmd.value("row").toInt(-1);
        if (m_Retry < 0 || m_Retry >= m_Status.size() ||
            !m_Status.at(m_Retry).toObject().value("retryable").toBool())
            return;
    } else {
        m_Paths.clear();
        const auto paths = cmd.value("paths").toArray();
        if (paths.isEmpty() || paths.size() > 100)
            return publish("error", "limit");
        for (auto path : paths)
            m_Paths << path.toString();
        m_Status = {};
        m_Snapshots.clear();
    }
    m_Busy = true;
    m_Cancel = false;
    m_Errors = 0;
    m_Job.clear();
    m_Body.clear();
    publish("checking");
    if (!m_Request)
        request(Operation::Capability);
}

void FileDropTransfer::request(Operation op)
{
    QUrl url;
    url.setScheme("https");
    url.setHost(m_Host.address);
    url.setPort(m_Host.httpsPort);
    QString path = "/api/v1/file-drop/";
    if (op == Operation::Capability)
        path += "capability";
    else {
        path += "jobs";
        if (op != Operation::Create)
            path += "/" + m_Job;
        if (op == Operation::Cancel)
            path += "/cancel";
    }
    url.setPath(path);
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::ManualRedirectPolicy);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    auto ssl = QSslConfiguration::defaultConfiguration();
    ssl.setLocalCertificate(m_Host.clientCertificate);
    ssl.setPrivateKey(m_Host.clientPrivateKey);
    req.setSslConfiguration(ssl);
    auto* reply = op == Operation::Create || op == Operation::Cancel
                      ? m_Network->post(req, op == Operation::Create ? m_Body : QByteArray())
                      : m_Network->get(req);
    m_Request = reply;
    QTimer::singleShot(10000, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > 256 * 1024)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, op] {
        m_Request.clear();
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result(op, status, QJsonDocument::fromJson(reply->readAll()).object());
    });
}

void FileDropTransfer::result(Operation op, int status, const QJsonObject& body)
{
    if (op == Operation::Capability) {
        if (status != 200 || body.value("version").toInt() != 1 ||
            !body.value("available").toBool() || body.value("sessionRef").toString().isEmpty()) {
            m_Busy = false;
            return publish("unavailable", body.value("reason").toString("unsupported"));
        }
        m_Destination = body.value("destinationLabel").toString();
        if (!m_Busy)
            return publish("ready");
        if (m_Cancel) {
            m_Busy = false;
            return publish("cancelled");
        }
        return submit(body);
    }
    // A lost creation response must reuse exactly the same request, including requestId.
    if ((!status || status >= 500 || body.isEmpty()) && ++m_Errors <= 3) {
        m_Timer.start(750);
        return;
    }
    const auto id = body.value("jobId").toString();
    if (status < 200 || status >= 300 ||
        !QRegularExpression("^[0-9a-f]{32}$").match(id).hasMatch() ||
        (!m_Job.isEmpty() && id != m_Job) ||
        body.value("items").toArray().size() != m_Items.size()) {
        stopReading();
        m_Busy = false;
        const bool rejected =
            op == Operation::Create && status >= 400 && status < 500 && m_Errors == 0;
        const auto reason =
            rejected ? body.value("error").toString("rejected") : QStringLiteral("unknown");
        for (int row : m_Rows) {
            auto item = m_Status.at(row).toObject();
            const auto state = item.value("state").toString();
            if (state == "saved" || state == "failed" || state == "cancelled")
                continue;
            item["state"] = rejected ? "failed" : "unknown";
            item["error"] = reason;
            item["retryable"] = rejected && !m_Cancel;
            m_Status.replace(row, item);
        }
        return publish("error", reason);
    }
    m_Errors = 0;
    m_Job = id;
    update(body);
}

void FileDropTransfer::submit(const QJsonObject& caps)
{
    m_Items.clear();
    m_Rows.clear();
    m_Sent.clear();
    m_LastIndex = -1;
    QJsonArray files;
    double remaining = caps.value("maxBatchBytes").toDouble();
    for (int row = 0; row < m_Paths.size(); ++row) {
        if (m_Retry >= 0 && row != m_Retry)
            continue;
        LocalFileOffers::Item item;
        auto error = LocalFileOffers::snapshotDrop(m_Paths[row], item);
        if (m_Retry >= 0) {
            const auto& before = m_Snapshots[row];
            if (item.volume != before.volume || item.fileId != before.fileId ||
                item.mtimeMs != before.mtimeMs || item.size != before.size)
                error = "changed";
        } else {
            m_Snapshots.append(item);
            m_Snapshots.last().dropLock.reset();
        }
        if (item.size > caps.value("maxFileBytes").toDouble() || item.size > remaining)
            error = "limit";
        const auto name = QFileInfo(m_Paths[row]).fileName();
        QJsonObject entry{ { "name", name },
                           { "size", double(item.size) },
                           { "state", error.isEmpty() ? "queued" : "skipped" },
                           { "error", QString::fromLatin1(error) } };
        if (m_Retry < 0)
            m_Status.append(entry);
        else
            m_Status.replace(row, entry);
        if (!error.isEmpty())
            continue;
        remaining -= item.size;
        files.append(QJsonObject{
            { "index", int(files.size()) }, { "name", name }, { "size", double(item.size) } });
        m_Items.append(item);
        m_Rows.append(row);
        m_Sent.append(0);
    }
    if (files.isEmpty()) {
        m_Busy = false;
        return publish("done");
    }
    do {
        m_Offer = randomId() + randomId();
    } while (m_Clipboard.contains(m_Offer));
    m_Body = QJsonDocument(QJsonObject{ { "version", 1 },
                                        { "sessionRef", caps.value("sessionRef") },
                                        { "requestId", randomId() },
                                        { "offerId", m_Offer },
                                        { "files", files } })
                 .toJson(QJsonDocument::Compact);
    request(Operation::Create);
}

void FileDropTransfer::update(const QJsonObject& body)
{
    const auto items = body.value("items").toArray();
    for (int i = 0; i < items.size(); ++i) {
        auto item = items.at(i).toObject();
        const int row = m_Rows[i];
        item["name"] = QFileInfo(m_Paths[row]).fileName();
        item["size"] = double(m_Items[i].size);
        item["retryable"] = item.value("state") == "failed" && item.value("retryable").toBool() &&
                            item.value("error") != "changed";
        m_Status.replace(row, item);
    }
    if (body.value("done").toBool()) {
        stopReading();
        m_Busy = false;
        return publish("done");
    }
    publish(m_Cancel ? "cancelling" : "sending");
    m_Timer.start(m_Cancel ? 250 : 500);
}
