#include "nvcomputer.h"
#include "pairedcertificate.h"
#include "reconnectbudget.h"
#include <Limelight.h>

#include <QHostInfo>
#include <QDebug>
#include <QUuid>
#include <QtNetwork/QNetworkReply>
#include <QEventLoop>
#include <QTimer>
#include <QXmlStreamReader>
#include <QSslKey>
#include <QImageReader>
#include <QtEndian>
#include <QNetworkProxy>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <memory>

#define FAST_FAIL_TIMEOUT_MS 2000
#define REQUEST_TIMEOUT_MS 5000
#define LAUNCH_TIMEOUT_MS 120000
#define RESUME_TIMEOUT_MS 30000
#define QUIT_TIMEOUT_MS 30000

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#define XML_NAME_EQUALS(x, y) ((x) == (y))
#else
#define XML_NAME_EQUALS(x, y) ((x) == (u##y))
#endif

NvHTTP::NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert, bool useTrueUid, QNetworkAccessManager* nam, QString uuid) :
    m_Nam(nam ? nam : new QNetworkAccessManager(this)),
    m_ServerCert(serverCert),
    m_UseTrueUid(useTrueUid),
    m_Uuid(uuid)
{
    m_BaseUrlHttp.setScheme("http");
    m_BaseUrlHttps.setScheme("https");

    setAddress(address);
    setHttpsPort(httpsPort);

    // Never use a proxy server
    QNetworkProxy noProxy(QNetworkProxy::NoProxy);
    m_Nam->setProxy(noProxy);
}

NvHTTP::NvHTTP(NvComputer* computer, QNetworkAccessManager* nam) :
    NvHTTP(computer->activeAddress, computer->activeHttpsPort, computer->serverCert, !computer->isNvidiaServerSoftware, nam, computer->uuid)
{
}

void NvHTTP::beginPairingAttempt()
{
    m_PairingId = QString::fromLatin1(QUuid::createUuid().toRfc4122().toHex().left(16));
}

void NvHTTP::setServerCert(QSslCertificate serverCert)
{
    m_ServerCert = serverCert;
}

void NvHTTP::setAddress(NvAddress address)
{
    Q_ASSERT(!address.isNull());

    m_Address = address;

    m_BaseUrlHttp.setHost(address.address());
    m_BaseUrlHttps.setHost(address.address());

    m_BaseUrlHttp.setPort(address.port());
}

void NvHTTP::setHttpsPort(uint16_t port)
{
    m_BaseUrlHttps.setPort(port);
}

void NvHTTP::setTrueUid(bool useTrueUid)
{
    m_UseTrueUid = useTrueUid;
}

void NvHTTP::setHostUuid(QString uuid)
{
    m_Uuid = uuid;
}

NvAddress NvHTTP::address()
{
    return m_Address;
}

QSslCertificate NvHTTP::serverCert()
{
    return m_ServerCert;
}

uint16_t NvHTTP::httpPort()
{
    return m_BaseUrlHttp.port();
}

uint16_t NvHTTP::httpsPort()
{
    return m_BaseUrlHttps.port();
}

QVector<int>
NvHTTP::parseQuad(QString quad)
{
    QVector<int> ret;

    // Return an empty vector for old GFE versions
    // that were missing GfeVersion.
    if (quad.isEmpty()) {
        return ret;
    }

    QStringList parts = quad.split(".");
    ret.reserve(parts.length());
    for (int i = 0; i < parts.length(); i++)
    {
        ret.append(parts.at(i).toInt());
    }

    return ret;
}

int
NvHTTP::getCurrentGame(QString serverInfo)
{
    // GFE 2.8 started keeping currentgame set to the last game played. As a result, it no longer
    // has the semantics that its name would indicate. To contain the effects of this change as much
    // as possible, we'll force the current game to zero if the server isn't in a streaming session.
    QString serverState = getXmlString(serverInfo, "state");
    if (serverState.endsWith("_SERVER_BUSY"))
    {
        return getXmlString(serverInfo, "currentgame").toInt();
    }
    else
    {
        return 0;
    }
}

bool NvHTTP::supportsPhysicalDisplayMode(const QString& serverInfo)
{
    return getXmlString(serverInfo, QStringLiteral("FoundationPhysicalScreenModes")) ==
           QStringLiteral("1");
}

QString NvHTTP::getPairedServerInfo(NvLogLevel logLevel, int timeoutMs)
{
    const QString serverInfo =
        openConnectionToString(m_BaseUrlHttps, "serverinfo", nullptr, timeoutMs, logLevel);
    verifyResponseStatus(serverInfo);
    if (!m_Uuid.isEmpty() && getXmlString(serverInfo, "uniqueid") != m_Uuid)
        throw GfeHttpResponseException(409, "Unexpected paired host UUID");
    return serverInfo;
}

QString
NvHTTP::getServerInfo(NvLogLevel logLevel, bool fastFail)
{
    QString serverInfo;

    // Check if we have a pinned cert and HTTPS port for this host yet
    if (!m_ServerCert.isNull() && httpsPort() != 0)
    {
        try
        {
            // Always try HTTPS first, since it properly reports
            // pairing status (and a few other attributes).
            serverInfo =
                getPairedServerInfo(logLevel, fastFail ? FAST_FAIL_TIMEOUT_MS : REQUEST_TIMEOUT_MS);
        }
        catch (const GfeHttpResponseException& e)
        {
            if (e.getStatusCode() == 401)
            {
                // Only a remote status from the paired TLS peer permits this
                // recovery. Local TLS failures are QtNetworkReplyException.
                serverInfo = openConnectionToString(m_BaseUrlHttp,
                                                    "serverinfo",
                                                    nullptr,
                                                    fastFail ? FAST_FAIL_TIMEOUT_MS : REQUEST_TIMEOUT_MS,
                                                    logLevel);
                verifyResponseStatus(serverInfo);
                // An unencrypted reply cannot override a paired TLS denial.
                if (getXmlString(serverInfo, "PairStatus") == "1")
                    throw;
            }
            else
            {
                // Rethrow real errors
                throw e;
            }
        }
    }
    else
    {
        // Only use HTTP prior to pairing or fetching HTTPS port
        serverInfo = openConnectionToString(m_BaseUrlHttp,
                                            "serverinfo",
                                            nullptr,
                                            fastFail ? FAST_FAIL_TIMEOUT_MS : REQUEST_TIMEOUT_MS,
                                            logLevel);
        verifyResponseStatus(serverInfo);

        if (!m_Uuid.isEmpty() && getXmlString(serverInfo, "uniqueid") != m_Uuid)
            throw GfeHttpResponseException(409, "Unexpected host UUID");

        // Populate the HTTPS port
        uint16_t httpsPort = getXmlString(serverInfo, "HttpsPort").toUShort();
        if (httpsPort == 0) {
            httpsPort = DEFAULT_HTTPS_PORT;
        }
        setHttpsPort(httpsPort);

        // If we just needed to determine the HTTPS port, we'll try again over
        // HTTPS now that we have the port number
        if (!m_ServerCert.isNull()) {
            return getServerInfo(logLevel, fastFail);
        }
    }

    if (!m_Uuid.isEmpty() && getXmlString(serverInfo, "uniqueid") != m_Uuid)
        throw GfeHttpResponseException(409, "Unexpected host UUID");
    return serverInfo;
}

void NvHTTP::startApp(QString verb, bool isGfe, int appId, PSTREAM_CONFIGURATION streamConfig,
                      bool sops, bool localAudio, int gamepadMask,
                      bool persistGameControllersOnDisconnect, QString& rtspSessionUrl,
                      int screenCombinationMode, const std::optional<bool>& useVdd,
                      const QString& displayName, RemoteStreamConfig& remoteStreamConfig,
                      HostPhysicalDisplayMode physicalDisplayMode)
{
    int riKeyId;

    memcpy(&riKeyId, streamConfig->remoteInputAesIv, sizeof(riKeyId));
    riKeyId = qFromBigEndian(riKeyId);
    // Using an FPS value over 60 causes SOPS to default to 720p60,
    // so force it to 0 to ensure the correct resolution is set. We
    // used to use 60 here but that locked the frame rate to 60 FPS
    // on GFE 3.20.3. We don't need this hack for Sunshine.
    QString appWidth = QString::number(streamConfig->width);
    QString appHeight = QString::number(streamConfig->height);
    QString appFps = QString::number((streamConfig->fps > 60 && isGfe) ? 0 : streamConfig->fps);

    // 流分辨率缩放覆盖
    if (remoteStreamConfig.originalStreamWidth > 0 && remoteStreamConfig.originalStreamHeight > 0) {
        appWidth = QString::number(remoteStreamConfig.originalStreamWidth);
        appHeight = QString::number(remoteStreamConfig.originalStreamHeight);
    }

    // 远程分辨率覆盖
    if (remoteStreamConfig.remoteResolution) {
        if (remoteStreamConfig.remoteResolutionWidth > 0) {
            appWidth = QString::number(remoteStreamConfig.remoteResolutionWidth);
        }
        if (remoteStreamConfig.remoteResolutionHeight > 0) {
            appHeight = QString::number(remoteStreamConfig.remoteResolutionHeight);
        }
    }
    // 远程帧率覆盖
    if (remoteStreamConfig.remoteFps) {
        if (remoteStreamConfig.remoteFpsRate > 0) {
            appFps = QString::number(remoteStreamConfig.remoteFpsRate);
        }
    }

    QString query =
        "appid=" + QString::number(appId) + "&mode=" + appWidth + "x" + appHeight + "x" + appFps +
        "&additionalStates=1&sops=" + QString::number(sops ? 1 : 0) + "&rikey=" +
        QByteArray(streamConfig->remoteInputAesKey, sizeof(streamConfig->remoteInputAesKey))
            .toHex() +
        "&rikeyid=" + QString::number(riKeyId) +
        (((streamConfig->supportedVideoFormats & VIDEO_FORMAT_MASK_10BIT) ||
          (streamConfig->hdrMode != 0 &&
           (streamConfig->supportedVideoFormats & VIDEO_FORMAT_PYROWAVE)))
             ? "&hdrMode=" + QString::number(streamConfig->hdrMode) +
                   "&clientHdrCapVersion=0&clientHdrCapSupportedFlagsInUint32=0&"
                   "clientHdrCapMetaDataId=NV_STATIC_METADATA_TYPE_1&clientHdrCapDisplayData="
                   "0x0x0x0x0x0x0x0x0x0x0"
             : "") +
        "&localAudioPlayMode=" + QString::number(localAudio ? 1 : 0) + "&surroundAudioInfo=" +
        QString::number(
            SURROUNDAUDIOINFO_FROM_AUDIO_CONFIGURATION(streamConfig->audioConfiguration)) +
        "&remoteControllersBitmap=" + QString::number(gamepadMask) +
        "&gcmap=" + QString::number(gamepadMask) +
        "&gcpersist=" + QString::number(persistGameControllersOnDisconnect ? 1 : 0);

    if (physicalDisplayMode == HostPhysicalDisplayMode::FollowHost) {
        if (screenCombinationMode != -1) {
            query += "&customScreenMode=" + QString::number(screenCombinationMode);
        }
        if (useVdd.has_value()) {
            query += "&useVdd=" + QString::number(*useVdd ? 1 : 0);
        }
        if (!displayName.isEmpty()) {
            query += "&display_name=" + QString::fromLatin1(QUrl::toPercentEncoding(displayName));
        }
    } else {
        // An older host silently ignores unknown launch parameters. Recheck the paired
        // host before starting or resuming a stream that depends on this extension.
        if (!supportsPhysicalDisplayMode(getPairedServerInfo(NVLL_ERROR, REQUEST_TIMEOUT_MS))) {
            throw QtNetworkReplyException(
                QNetworkReply::ProtocolInvalidOperationError,
                tr("This host does not support the selected physical display mode. To stream using "
                   "the host settings, open Host physical display on the host card and select Use "
                   "host setting."));
        }
        query += physicalDisplayMode == HostPhysicalDisplayMode::ScreenOff
                     ? QStringLiteral("&physicalScreenMode=off")
                     : QStringLiteral("&physicalScreenMode=artwork");
    }
    if (remoteStreamConfig.maxBrightness > 0) {
        query += "&maxBrightness="+QString::number(remoteStreamConfig.maxBrightness, 'f', 3)+
                 "&minBrightness="+QString::number(remoteStreamConfig.minBrightness, 'f', 6)+
                 "&maxAverageBrightness="+QString::number(remoteStreamConfig.maxAverageBrightness, 'f', 3);
    }
    if (remoteStreamConfig.sdrWhiteBrightness >= 50.0f &&
            remoteStreamConfig.sdrWhiteBrightness <= 1000.0f) {
        // Foundation Sunshine parses this extension as an integer number of
        // nits. It uses the value to re-anchor SDR-referred content before
        // converting the host's scRGB desktop to the negotiated HDR transfer.
        query += "&sdrBrightness="+
                 QString::number(qRound(remoteStreamConfig.sdrWhiteBrightness));
    }

    query += LiGetLaunchUrlQueryParameters();

    QString response = openConnectionToString(m_BaseUrlHttps,
                                              verb,
                                              query,
                                              LAUNCH_TIMEOUT_MS);

    qInfo() << "Launch response:" << response;

    // Throws if the request failed
    verifyResponseStatus(response);

    rtspSessionUrl = getXmlString(response, "sessionUrl0");
}

void
NvHTTP::quitApp()
{
    QString response =
            openConnectionToString(m_BaseUrlHttps,
                                   "cancel",
                                   nullptr,
                                   QUIT_TIMEOUT_MS);

    qInfo() << "Quit response:" << response;

    // Throws if the request failed
    verifyResponseStatus(response);

    // Newer GFE versions will just return success even if quitting fails
    // if we're not the original requester.
    if (getCurrentGame(getServerInfo(NvHTTP::NVLL_ERROR)) != 0) {
        // Generate a synthetic GfeResponseException letting the caller know
        // that they can't kill someone else's stream.
        throw GfeHttpResponseException(599, "");
    }
}

QVector<NvDisplayMode>
NvHTTP::getDisplayModeList(QString serverInfo)
{
    QXmlStreamReader xmlReader(serverInfo);
    QVector<NvDisplayMode> modes;

    while (!xmlReader.atEnd()) {
        while (xmlReader.readNextStartElement()) {
            auto name = xmlReader.name();
            if (XML_NAME_EQUALS(name, "DisplayMode")) {
                modes.append(NvDisplayMode());
            }
            else if (!modes.isEmpty()) {
                if (XML_NAME_EQUALS(name, "Width")) {
                    modes.last().width = xmlReader.readElementText().toInt();
                }
                else if (XML_NAME_EQUALS(name, "Height")) {
                    modes.last().height = xmlReader.readElementText().toInt();
                }
                else if (XML_NAME_EQUALS(name, "RefreshRate")) {
                    modes.last().refreshRate = xmlReader.readElementText().toInt();
                }
            }
        }
    }

    return modes;
}

QVector<NvApp>
NvHTTP::getAppList()
{
    QString appxml = openConnectionToString(m_BaseUrlHttps,
                                            "applist",
                                            nullptr,
                                            REQUEST_TIMEOUT_MS,
                                            NvLogLevel::NVLL_ERROR);
    verifyResponseStatus(appxml);

    QXmlStreamReader xmlReader(appxml);
    QVector<NvApp> apps;
    while (!xmlReader.atEnd()) {
        while (xmlReader.readNextStartElement()) {
            auto name = xmlReader.name();
            if (XML_NAME_EQUALS(name, "App")) {
                // We must have a valid app before advancing to the next one
                if (!apps.isEmpty() && !apps.last().isInitialized()) {
                    qWarning() << "Invalid applist XML";
                    throw std::runtime_error("Invalid applist XML");
                }
                apps.append(NvApp());
            }
            else if (!apps.isEmpty()) {
                if (XML_NAME_EQUALS(name, "AppTitle")) {
                    // If an app has no name, Sunshine may send us <AppTitle/>,
                    // which readElementText() returns as a null QString.
                    // We want to treat this as an empty QString instead, so we
                    // will explicitly convert it. An empty string will satisfy
                    // NvApp's isInitialized() check.
                    QString name = xmlReader.readElementText();
                    if (name.isNull()) {
                        name = "";
                    }
                    apps.last().name = name;
                }
                else if (XML_NAME_EQUALS(name, "ID")) {
                    apps.last().id = xmlReader.readElementText().toInt();
                }
                else if (XML_NAME_EQUALS(name, "IsHdrSupported")) {
                    apps.last().hdrSupported = xmlReader.readElementText() == "1";
                }
                else if (XML_NAME_EQUALS(name, "IsAppCollectorGame")) {
                    apps.last().isAppCollectorGame = xmlReader.readElementText() == "1";
                }
            }
        }
    }

    if (xmlReader.hasError() || (!apps.isEmpty() && !apps.last().isInitialized()))
        throw std::runtime_error("Invalid applist XML");
    return apps;
}

QVariantList
NvHTTP::getDisplays()
{
    QVariantList displays;

    try {
        QString response = openConnectionToString(m_BaseUrlHttps,
                                                   "displays",
                                                   nullptr,
                                                   REQUEST_TIMEOUT_MS,
                                                   NvLogLevel::NVLL_VERBOSE);

        QJsonParseError parseError;
        QJsonDocument doc = QJsonDocument::fromJson(response.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            qWarning() << "Failed to parse displays JSON:" << parseError.errorString();
            return displays;
        }

        QJsonObject root = doc.object();
        int statusCode = root.value("status_code").toInt(0);
        if (statusCode != 200) {
            qWarning() << "getDisplays failed:" << root.value("status_message").toString();
            return displays;
        }

        QJsonArray displaysArray = root.value("displays").toArray();
        for (int i = 0; i < displaysArray.size(); i++) {
            QJsonObject displayObj = displaysArray[i].toObject();

            const QString displayName = displayObj.value("display_name").toString();
            QString friendlyName = displayObj.value("friendly_name").toString();
            if (friendlyName.isEmpty()) {
                friendlyName = displayName;
            }
            if (friendlyName.isEmpty()) {
                friendlyName = QString("Display %1").arg(i + 1);
            }

            QString displayTarget = displayObj.value("device_id").toString();
            if (displayTarget.isEmpty()) {
                displayTarget = displayName.isEmpty() ? friendlyName : displayName;
            }

            QVariantMap display;
            display["name"] = friendlyName;
            display["id"] = QStringLiteral("physical:%1:%2").arg(i).arg(displayTarget);
            display["target"] = displayTarget;
            displays.append(display);
        }
    } catch (...) {
        qWarning() << "Exception in getDisplays()";
    }

    return displays;
}

void
NvHTTP::verifyResponseStatus(QString xml)
{
    QXmlStreamReader xmlReader(xml);

    while (xmlReader.readNextStartElement())
    {
        if (XML_NAME_EQUALS(xmlReader.name(), "root"))
        {
            // Status code can be 0xFFFFFFFF in some rare cases on GFE 3.20.3, and
            // QString::toInt() will fail in that case, so use QString::toUInt()
            // and cast the result to an int instead.
            int statusCode = (int)xmlReader.attributes().value("status_code").toUInt();
            if (statusCode == 200)
            {
                // Successful
                return;
            }
            else
            {
                QString statusMessage = xmlReader.attributes().value("status_message").toString();
                if (statusCode != 401) {
                    // 401 is expected for unpaired PCs when we fetch serverinfo over HTTPS
                    qWarning() << "Request failed:" << statusCode << statusMessage;
                }
                if (statusCode == -1 && statusMessage == "Invalid") {
                    // Special case handling an audio capture error which GFE doesn't
                    // provide any useful status message for.
                    statusCode = 418;
                    statusMessage = tr("Missing audio capture device. Reinstalling GeForce Experience should resolve this error.");
                }
                throw GfeHttpResponseException(statusCode, statusMessage);
            }
        }
    }

    throw GfeHttpResponseException(-1, "Malformed XML (missing root element)");
}

QImage
NvHTTP::getBoxArt(int appId)
{
    QNetworkReply* reply = openConnection(m_BaseUrlHttps,
                                          "appasset",
                                          "appid="+QString::number(appId)+
                                          "&AssetType=2&AssetIdx=0",
                                          REQUEST_TIMEOUT_MS,
                                          NvLogLevel::NVLL_VERBOSE);
    QImage image = QImageReader(reply).read();
    delete reply;

    return image;
}

QByteArray
NvHTTP::getXmlStringFromHex(QString xml,
                            QString tagName)
{
    return QByteArray::fromHex(getXmlString(xml, tagName).toUtf8());
}

QString
NvHTTP::getXmlString(QString xml,
                     QString tagName)
{
    QXmlStreamReader xmlReader(xml);

    while (!xmlReader.atEnd())
    {
        if (xmlReader.readNext() != QXmlStreamReader::StartElement)
        {
            continue;
        }

        if (xmlReader.name() == tagName)
        {
            return xmlReader.readElementText();
        }
    }

    return QString();
}

void NvHTTP::handleSslErrors(QNetworkReply* reply, const QList<QSslError>& errors)
{
    if (PairedCertificate::canIgnoreErrors(m_ServerCert, errors)) {
        reply->ignoreSslErrors(errors);
    }
}

QString
NvHTTP::openConnectionToString(QUrl baseUrl,
                               QString command,
                               QString arguments,
                               int timeoutMs,
                               NvLogLevel logLevel)
{
    const qint64 limit = m_PairingId.isEmpty() ? 0 : 1024 * 1024;
    QNetworkReply* reply = openConnection(baseUrl, command, arguments, timeoutMs, logLevel, limit);
    QString ret;

    QTextStream stream(reply);

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    stream.setEncoding(QStringConverter::Utf8);
#else
    stream.setCodec("UTF-8");
#endif

    ret = stream.readAll();
    delete reply;

    return ret;
}

UsbForwarding::Capability NvHTTP::getUsbForwardingCapability()
{
    if (m_ServerCert.isNull() || httpsPort() == 0) {
        throw GfeHttpResponseException(401, "USB forwarding requires a paired host");
    }
    std::unique_ptr<QNetworkReply> reply(openConnection(m_BaseUrlHttps,
        "api/v1/usb-forwarding", QString(), 5000, NVLL_NONE, 4096));
    // A normally trusted certificate may not emit sslErrors at all. Require
    // the paired leaf certificate even on that path before accepting credentials.
    if (!PairedCertificate::matches(m_ServerCert, reply->sslConfiguration().peerCertificate())) {
        throw QtNetworkReplyException(QNetworkReply::SslHandshakeFailedError,
                                      "USB forwarding host certificate mismatch");
    }
    if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
        throw GfeHttpResponseException(400, "USB capability request failed");
    }
    const auto capability = UsbForwarding::Capability::parse(reply->readAll());
    if (!capability) throw GfeHttpResponseException(400, "Invalid USB capability response");
    return *capability;
}

bool
NvHTTP::getAbrCapabilities(int* hostMaxBitrateKbps)
{
    QJsonObject response = openJsonConnectionToObject(m_BaseUrlHttps,
                                                      "api/abr/capabilities",
                                                      QJsonObject(),
                                                      false,
                                                      FAST_FAIL_TIMEOUT_MS,
                                                      NvLogLevel::NVLL_ERROR);
    if (hostMaxBitrateKbps != nullptr) {
        *hostMaxBitrateKbps = response.value("hostMaxBitrate").toInt(0);
    }

    return response.value("supported").toBool(false);
}

QJsonObject
NvHTTP::configureAbr(bool enabled,
                     int minBitrateKbps,
                     int maxBitrateKbps,
                     QString mode,
                     int timeoutMs)
{
    QJsonObject body;
    body["enabled"] = enabled;
    if (enabled) {
        body["minBitrate"] = minBitrateKbps;
        body["maxBitrate"] = maxBitrateKbps;
        body["mode"] = mode;
    }

    return openJsonConnectionToObject(m_BaseUrlHttps,
                                      "api/abr",
                                      body,
                                      true,
                                      timeoutMs,
                                      NvLogLevel::NVLL_ERROR);
}

QJsonObject
NvHTTP::sendAbrFeedback(double packetLoss,
                        double rttMs,
                        double decodeFps,
                        int droppedFrames,
                        int currentBitrateKbps,
                        int timeoutMs)
{
    QJsonObject body;
    body["packetLoss"] = packetLoss;
    body["rttMs"] = rttMs;
    body["decodeFps"] = decodeFps;
    body["droppedFrames"] = droppedFrames;
    body["currentBitrate"] = currentBitrateKbps;

    return openJsonConnectionToObject(m_BaseUrlHttps,
                                      "api/abr/feedback",
                                      body,
                                      true,
                                      timeoutMs,
                                      NvLogLevel::NVLL_ERROR);
}

QNetworkReply*
NvHTTP::openConnection(QUrl baseUrl,
                       QString command,
                       QString arguments,
                       int timeoutMs,
                       NvLogLevel logLevel,
                       qint64 maxResponseBytes)
{
    if (m_ReconnectBudget && m_ReconnectBudget->stopped()) {
        throw QtNetworkReplyException(QNetworkReply::OperationCanceledError, "Reconnect stopped");
    }
    // Port must be set
    Q_ASSERT(baseUrl.port(0) != 0);

    // Build a URL for the request
    QUrl url(baseUrl);
    url.setPath("/" + command);

    // Get clientname - prefer pairname if available, otherwise use local hostname
    QString clientname = QHostInfo::localHostName().toUtf8();
    if (!m_Uuid.isEmpty()) {
        QString pairname = NvComputer::getPairname(m_Uuid);
        if (!pairname.isEmpty()) {
            clientname = pairname;
        }
    }

    if (!m_PairingId.isEmpty())
        logLevel = NVLL_NONE;

    // Use a placeholder UID for GFE allow them to quit games for each other.
    const auto uid =
        m_UseTrueUid ? IdentityManager::get()->getUniqueId() : QStringLiteral("0123456789ABCDEF");
    url.setQuery("uniqueid=" + (m_PairingId.isEmpty() ? uid : m_PairingId) +
                 "&uuid=" + QUuid::createUuid().toRfc4122().toHex() +
                 "&clientname=" + QString::fromLatin1(QUrl::toPercentEncoding(clientname)) +
                 (!arguments.isNull() ? ("&" + arguments) : ""));

    QNetworkRequest request(url);

    // Host-control endpoints must never forward credentials to another URL.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);

    // Add our client certificate
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Disable HTTP/2 (GFE 3.22 doesn't like it) and Qt 6 enables it by default
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif


    // Use fine-grained idle timeouts to avoid calling QNetworkAccessManager::clearAccessCache(),
    // which tears down the NAM's global thread each time. We must not keep persistent connections
    // or GFE will puke.
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, -1);
#elif QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    auto sslErrorsConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    auto pinnedConnection = PairedCertificate::enforce(m_Nam, this, m_ServerCert);
    QNetworkReply* reply = m_Nam->get(request);

    // Run the request with a timeout if requested
    QEventLoop loop;
    bool oversized = false;
    if (maxResponseBytes > 0) {
        reply->setReadBufferSize(maxResponseBytes + 1);
        connect(reply, &QNetworkReply::readyRead, &loop, [&] {
            if (reply->bytesAvailable() > maxResponseBytes) {
                oversized = true;
                reply->abort();
            }
        });
    }
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    if (timeoutMs) {
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    }
    if (logLevel >= NvLogLevel::NVLL_VERBOSE) {
        qInfo() << "Executing request:" << url.toString();
    }
    if (!reply->isFinished()) {
        if (m_ReconnectBudget) {
            m_ReconnectBudget->waitForRequest(loop);
        } else {
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        }
    }

    // Abort the request if it timed out
    if (!reply->isFinished())
    {
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << "Aborting timed out request for" << url.toString();
        }
        reply->abort();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    // If we couldn't use fine-grained connection idle timeouts, kill them all now
    m_Nam->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);
    disconnect(pinnedConnection);
    if (url.scheme() == QStringLiteral("https") &&
        (reply->error() == QNetworkReply::NoError ||
         !reply->sslConfiguration().peerCertificate().isNull()) &&
        !PairedCertificate::matches(m_ServerCert, reply->sslConfiguration().peerCertificate())) {
        delete reply;
        throw QtNetworkReplyException(QNetworkReply::SslHandshakeFailedError,
                                      "Server certificate mismatch");
    }

    // Handle error
    if (oversized) {
        delete reply;
        throw GfeHttpResponseException(400, "Host response too large");
    }
    if (reply->error() != QNetworkReply::NoError)
    {
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << command << "request failed with error:" << reply->error();
        }

        if (reply->error() == QNetworkReply::OperationCanceledError) {
            QtNetworkReplyException exception(QNetworkReply::TimeoutError, "Request timed out");
            delete reply;
            throw exception;
        } else {
            QtNetworkReplyException exception(reply->error(), reply->errorString());
            delete reply;
            throw exception;
        }
    }

    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (httpStatus >= 300 && httpStatus < 400) {
        delete reply;
        throw GfeHttpResponseException(httpStatus, "Host API redirects are not allowed");
    }
    return reply;
}

QJsonObject
NvHTTP::openJsonConnectionToObject(QUrl baseUrl,
                                   QString command,
                                   QJsonObject body,
                                   bool post,
                                   int timeoutMs,
                                   NvLogLevel logLevel)
{
    QNetworkReply* reply = openJsonConnection(baseUrl, command, body, post, timeoutMs, logLevel);
    QByteArray response = reply->readAll();
    delete reply;

    QJsonParseError parseError;
    QJsonDocument document = QJsonDocument::fromJson(response, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        qWarning() << command << "JSON response parse failed:" << parseError.errorString();
        throw GfeHttpResponseException(-1, "Malformed JSON response");
    }

    return document.object();
}

QNetworkReply* NvHTTP::postEnrollment(QString action, QJsonObject body, bool refreshOnly)
{
    return openJsonConnection(m_BaseUrlHttps, "api/v1/easytier-enrollment/" + action, body, true,
                              REQUEST_TIMEOUT_MS, NVLL_NONE, refreshOnly);
}

QNetworkReply* NvHTTP::openJsonConnection(QUrl baseUrl, QString command, QJsonObject body,
                                          bool post, int timeoutMs, NvLogLevel logLevel,
                                          bool refreshOnly)
{
    if (m_ReconnectBudget && m_ReconnectBudget->stopped()) {
        throw QtNetworkReplyException(QNetworkReply::OperationCanceledError, "Reconnect stopped");
    }
    // Port must be set
    Q_ASSERT(baseUrl.port(0) != 0);

    QUrl url(baseUrl);
    url.setPath("/" + command);

    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    if (refreshOnly)
        request.setRawHeader("X-EasyTier-Refresh-Only", "1");
    request.setSslConfiguration(IdentityManager::get()->getSslConfig());

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Disable HTTP/2 (GFE 3.22 doesn't like it) and Qt 6 enables it by default
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
#endif

#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    // Use fine-grained idle timeouts to avoid calling QNetworkAccessManager::clearAccessCache(),
    // which tears down the NAM's global thread each time. We must not keep persistent connections
    // or GFE will puke.
    request.setAttribute(QNetworkRequest::ConnectionCacheExpiryTimeoutSecondsAttribute, 0);
#endif

    auto sslErrorsConnection = connect(m_Nam, &QNetworkAccessManager::sslErrors, this, &NvHTTP::handleSslErrors);
    auto pinnedConnection = PairedCertificate::enforce(m_Nam, this, m_ServerCert);
    QNetworkReply* reply = post ?
                m_Nam->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact)) :
                m_Nam->get(request);

    QEventLoop loop;
    if (command.startsWith(QStringLiteral("api/v1/easytier-enrollment/"))) {
        reply->setReadBufferSize(4097);
        connect(reply, &QNetworkReply::readyRead, &loop, [reply] {
            if (reply->bytesAvailable() > 4096)
                reply->abort();
        });
    }
    connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
    if (timeoutMs) {
        QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    }
    if (logLevel >= NvLogLevel::NVLL_VERBOSE) {
        qInfo() << "Executing JSON request:" << url.toString();
    }
    if (!reply->isFinished()) {
        if (m_ReconnectBudget) {
            m_ReconnectBudget->waitForRequest(loop);
        } else {
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        }
    }

    if (!reply->isFinished())
    {
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << "Aborting timed out JSON request for" << url.toString();
        }
        reply->abort();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
    m_Nam->clearAccessCache();
#endif
    disconnect(sslErrorsConnection);
    disconnect(pinnedConnection);
    if (url.scheme() == QStringLiteral("https") &&
        (reply->error() == QNetworkReply::NoError ||
         !reply->sslConfiguration().peerCertificate().isNull()) &&
        !PairedCertificate::matches(m_ServerCert, reply->sslConfiguration().peerCertificate())) {
        delete reply;
        throw QtNetworkReplyException(QNetworkReply::SslHandshakeFailedError,
                                      "Server certificate mismatch");
    }

    if (command.startsWith(QStringLiteral("api/v1/easytier-enrollment/")) &&
        PairedCertificate::matches(m_ServerCert, reply->sslConfiguration().peerCertificate())) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 403 || status == 404 || status == 503 ||
            ((status == 409 || (refreshOnly && status == 410)) &&
             command.endsWith(QStringLiteral("/complete"))))
            return reply;
    }
    if (reply->error() != QNetworkReply::NoError)
    {
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << command << "JSON request failed with error:" << reply->error();
        }

        if (reply->error() == QNetworkReply::OperationCanceledError) {
            QtNetworkReplyException exception(QNetworkReply::TimeoutError, "Request timed out");
            delete reply;
            throw exception;
        } else {
            QtNetworkReplyException exception(reply->error(), reply->errorString());
            delete reply;
            throw exception;
        }
    }

    int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (httpStatus >= 300 && httpStatus < 400) {
        delete reply;
        throw GfeHttpResponseException(httpStatus, "Host API redirects are not allowed");
    }
    if (httpStatus >= 400) {
        QString errorText = QString::fromUtf8(reply->readAll());
        if (logLevel >= NvLogLevel::NVLL_ERROR) {
            qWarning() << command << "JSON request failed with HTTP status" << httpStatus << errorText;
        }
        delete reply;
        throw GfeHttpResponseException(httpStatus, errorText);
    }

    return reply;
}
