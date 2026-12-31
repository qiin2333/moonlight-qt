#include "streamqualityprobe.h"
#include "identitymanager.h"
#include "pairedcertificate.h"

#include <QJsonDocument>
#include <QNetworkProxy>
#include <QUuid>
#include <QUrlQuery>

StreamQualityProbe::StreamQualityProbe(QObject* parent, QString address, quint16 httpsPort,
                                       QSslCertificate certificate)
    : QObject(parent), m_Certificate(std::move(certificate)),
      m_Nonce(QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1())
{
    m_Url.setScheme("https");
    m_Url.setHost(address);
    m_Url.setPort(httpsPort);
    m_Manager.setProxy(QNetworkProxy::NoProxy);
    PairedCertificate::enforce(&m_Manager, this, m_Certificate);
    connect(&m_Manager, &QNetworkAccessManager::sslErrors, this,
            [this](QNetworkReply* reply, const QList<QSslError>& errors) {
                if (PairedCertificate::canIgnoreErrors(m_Certificate, errors))
                    reply->ignoreSslErrors(errors);
            });
    m_Timeout.setSingleShot(true);
    connect(&m_Timeout, &QTimer::timeout, this, [this] { finish("failed"); });
}

void StreamQualityProbe::start()
{
    request(0);
}

void StreamQualityProbe::cancel()
{
    m_Timeout.stop();
    if (m_Reply) {
        auto* reply = m_Reply;
        m_Reply = nullptr;
        reply->disconnect(this);
        if (!reply->isFinished())
            reply->abort();
        reply->deleteLater();
    }
}

void StreamQualityProbe::finish(const QString& error, const QVariantMap& result)
{
    cancel();
    emit finished(error, result);
}

void StreamQualityProbe::request(int bytes)
{
    m_Expected = bytes;
    m_Received = 0;
    m_Capabilities.clear();
    QUrl url = m_Url;
    url.setPath(bytes ? "/api/network/probe" : "/api/network/capabilities");
    if (bytes) {
        QUrlQuery query;
        query.addQueryItem("bytes", QString::number(bytes));
        query.addQueryItem("nonce", QString::fromLatin1(m_Nonce));
        url.setQuery(query);
    }
    QNetworkRequest req(url);
    req.setSslConfiguration(IdentityManager::get()->getSslConfig());
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::ManualRedirectPolicy);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif
    req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    req.setRawHeader("Accept-Encoding", "identity");
    m_Timeout.start(6000);
    m_RequestTime.start();
    m_Reply = m_Manager.get(req);
    m_Reply->setReadBufferSize(64 * 1024);
    connect(m_Reply, &QNetworkReply::readyRead, this, &StreamQualityProbe::receive);
    connect(m_Reply, &QNetworkReply::finished, this, &StreamQualityProbe::complete);
    if (bytes)
        emit progress(m_Previous, m_Previous ? m_Previous + bytes : m_Limits.maximum);
}

void StreamQualityProbe::receive()
{
    if (!m_Reply || !m_Reply->bytesAvailable())
        return;
    const auto chunk = m_Reply->readAll();
    if (chunk.size() > (m_Expected ? m_Expected : 8192) - m_Received) {
        finish("failed");
        return;
    }
    if (m_Expected && !chunk.isEmpty()) {
        m_LastNs = m_RequestTime.nsecsElapsed();
        if (!m_Received) {
            m_FirstNs = m_LastNs;
            m_FirstChunk = int(chunk.size());
        }
    }
    m_Received += int(chunk.size());
    if (m_Expected)
        emit progress(m_Previous + m_Received,
                      m_Previous ? m_Previous + m_Expected : m_Limits.maximum);
    else
        m_Capabilities.append(chunk);
}

void StreamQualityProbe::complete()
{
    receive();
    if (!m_Reply)
        return;
    auto* reply = m_Reply;
    const auto elapsed = m_RequestTime.nsecsElapsed();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!PairedCertificate::matches(m_Certificate, reply->sslConfiguration().peerCertificate())) {
        finish("failed");
        return;
    }
    if (status != 200 || reply->error() != QNetworkReply::NoError) {
        finish(status == 409   ? "busy"
               : status == 429 ? "limited"
               : status == 404 ? "unsupported"
               : status == 403 ? "unpaired"
                               : "failed");
        return;
    }
    if (!m_Expected) {
        const auto limits =
            StreamQuality::Limits::parse(QJsonDocument::fromJson(m_Capabilities).object());
        if (!limits.maximum) {
            finish("unsupported");
            return;
        }
        m_Limits = limits;
        m_Latency[m_Round++] = elapsed / 1000000.0;
        cancel();
        request(m_Round == int(m_Latency.size()) ? m_Limits.first() : 0);
        return;
    }
    if (reply->rawHeader("X-Bandwidth-Probe-Version") != "1" ||
        reply->rawHeader("X-Bandwidth-Probe-Nonce") != m_Nonce || m_Received != m_Expected ||
        elapsed <= 0) {
        finish("failed");
        return;
    }
    m_Transfers.add(m_Received, m_FirstChunk, m_FirstNs, m_LastNs);
    const int followUp = m_Previous ? 0 : m_Limits.followUp(elapsed);
    m_Previous += m_Received;
    if (followUp) {
        cancel();
        request(followUp);
        return;
    }
    const auto result =
        StreamQuality::measurement(m_Latency, m_Transfers.bytes(), m_Transfers.durationNs());
    finish(result.isEmpty() ? QStringLiteral("failed") : QString(), result);
}
