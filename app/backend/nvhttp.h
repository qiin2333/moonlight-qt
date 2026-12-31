#pragma once

#include "identitymanager.h"
#include "hostphysicaldisplaymode.h"
#include "nvapp.h"
#include "nvaddress.h"
#include "remotecomputer.h"
#include "usbforwardingcapability.h"

#include <Limelight.h>

#include <QUrl>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QJsonObject>
#include <QVariant>

#include <optional>

class NvComputer;
class ReconnectBudget;

class NvDisplayMode
{
public:
    bool operator==(const NvDisplayMode& other) const
    {
        return width == other.width &&
                height == other.height &&
                refreshRate == other.refreshRate;
    }

    int width;
    int height;
    int refreshRate;
};
Q_DECLARE_TYPEINFO(NvDisplayMode, Q_PRIMITIVE_TYPE);

class GfeHttpResponseException : public std::exception
{
public:
    GfeHttpResponseException(int statusCode, QString message) :
        m_StatusCode(statusCode),
        m_StatusMessage(message.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_StatusMessage.constData();
    }

    const char* getStatusMessage() const
    {
        return m_StatusMessage.constData();
    }

    int getStatusCode() const
    {
        return m_StatusCode;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_StatusMessage) + " (Error " + QString::number(m_StatusCode) + ")";
    }

private:
    int m_StatusCode;
    QByteArray m_StatusMessage;
};

class QtNetworkReplyException : public std::exception
{
public:
    QtNetworkReplyException(QNetworkReply::NetworkError error, QString errorText) :
        m_Error(error),
        m_ErrorText(errorText.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_ErrorText.constData();
    }

    const char* getErrorText() const
    {
        return m_ErrorText.constData();
    }

    QNetworkReply::NetworkError getError() const
    {
        return m_Error;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_ErrorText) + " (Error " + QString::number(m_Error) + ")";
    }

private:
    QNetworkReply::NetworkError m_Error;
    QByteArray m_ErrorText;
};

class NvHTTP : public QObject
{
    Q_OBJECT

public:
    enum NvLogLevel {
        NVLL_NONE,
        NVLL_ERROR,
        NVLL_VERBOSE
    };

    // An injected manager is exclusive to sequential NvHTTP requests on its
    // owning thread. Changing the paired identity discards cached connections.
    explicit NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert, bool useTrueUid = false, QNetworkAccessManager* nam = nullptr, QString uuid = "");

    explicit NvHTTP(NvComputer* computer, QNetworkAccessManager* nam = nullptr);

    static
    int
    getCurrentGame(QString serverInfo);

    QString
    getServerInfo(NvLogLevel logLevel, bool fastFail = false);

    static bool supportsPhysicalDisplayMode(const QString& serverInfo);

    static
    void
    verifyResponseStatus(QString xml);

    static
    QString
    getXmlString(QString xml,
                 QString tagName);

    static
    QByteArray
    getXmlStringFromHex(QString xml,
                        QString tagName);

    QString
    openConnectionToString(QUrl baseUrl,
                           QString command,
                           QString arguments,
                           int timeoutMs,
                           NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    UsbForwarding::Capability getUsbForwardingCapability();

    bool
    getAbrCapabilities(int* hostMaxBitrateKbps = nullptr);

    QJsonObject
    configureAbr(bool enabled,
                 int minBitrateKbps,
                 int maxBitrateKbps,
                 QString mode,
                 int timeoutMs = 2000);

    QJsonObject
    sendAbrFeedback(double packetLoss,
                    double rttMs,
                    double decodeFps,
                    int droppedFrames,
                    int currentBitrateKbps,
                    int timeoutMs = 2000);

    void setServerCert(QSslCertificate serverCert);
    void setReconnectBudget(const ReconnectBudget* budget) { m_ReconnectBudget = budget; }
    void setAddress(NvAddress address);
    void setHttpsPort(uint16_t port);
    void setTrueUid(bool useTrueUid);
    void setHostUuid(QString uuid);

    NvAddress address();

    QSslCertificate serverCert();

    uint16_t httpPort();

    uint16_t httpsPort();

    static
    QVector<int>
    parseQuad(QString quad);

    void
    quitApp();

    void
    startApp(QString verb, bool isGfe, int appId, PSTREAM_CONFIGURATION streamConfig, bool sops,
             bool localAudio, int gamepadMask, bool persistGameControllersOnDisconnect,
             QString& rtspSessionUrl, int screenCombinationMode, const std::optional<bool>& useVdd,
             const QString& displayName, RemoteStreamConfig& remoteStreamConfig,
             HostPhysicalDisplayMode physicalDisplayMode = HostPhysicalDisplayMode::FollowHost);

    QVector<NvApp>
    getAppList();

    QVariantList
    getDisplays();

    QImage
    getBoxArt(int appId);

    static
    QVector<NvDisplayMode>
    getDisplayModeList(QString serverInfo);

    QUrl m_BaseUrlHttp;
    QUrl m_BaseUrlHttps;
    QNetworkReply* postEnrollment(QString action, QJsonObject body, bool refreshOnly = false);
    void beginPairingAttempt();
    QString getPairedServerInfo(NvLogLevel logLevel, int timeoutMs);

private:
    void
    handleSslErrors(QNetworkReply* reply, const QList<QSslError>& errors);

    QNetworkReply*
    openConnection(QUrl baseUrl,
                   QString command,
                   QString arguments,
                   int timeoutMs,
                   NvLogLevel logLevel,
                   qint64 maxResponseBytes = 0);

    QNetworkReply*
    openJsonConnection(QUrl baseUrl,
                       QString command,
                       QJsonObject body,
                       bool post,
                       int timeoutMs,
                       NvLogLevel logLevel,
                       bool refreshOnly = false);

    QJsonObject
    openJsonConnectionToObject(QUrl baseUrl,
                               QString command,
                               QJsonObject body,
                               bool post,
                               int timeoutMs,
                               NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    NvAddress m_Address;
    const ReconnectBudget* m_ReconnectBudget = nullptr;
    QNetworkAccessManager* m_Nam;
    QSslCertificate m_ServerCert;
    bool m_UseTrueUid;
    QString m_Uuid;
    QString m_PairingId;
};
