#pragma once

#include "streamquality.h"
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QSslCertificate>
#include <QTimer>
#include <QUrl>

// One short-lived, pinned HTTPS connection pool per user-initiated test.
class StreamQualityProbe final : public QObject
{
    Q_OBJECT

public:
    StreamQualityProbe(QObject* parent, QString address, quint16 httpsPort,
                       QSslCertificate certificate);
    void start();
    void cancel();

signals:
    void progress(int received, int total);
    void finished(QString error, QVariantMap result);

private:
    void request(int bytes);
    void receive();
    void complete();
    void finish(const QString& error, const QVariantMap& result = {});

    QNetworkAccessManager m_Manager;
    QNetworkReply* m_Reply = nullptr;
    QUrl m_Url;
    const QSslCertificate m_Certificate;
    const QByteArray m_Nonce;
    QTimer m_Timeout;
    QElapsedTimer m_RequestTime;
    StreamQuality::Limits m_Limits;
    std::array<double, 4> m_Latency{};
    int m_Round = 0;
    int m_Expected = 0;
    int m_Received = 0;
    int m_Previous = 0;
    StreamQuality::Transfers m_Transfers;
    int m_FirstChunk = 0;
    qint64 m_FirstNs = 0;
    qint64 m_LastNs = 0;
    QByteArray m_Capabilities;
};
