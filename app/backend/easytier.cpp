#include "easytier.h"
#include "identitymanager.h"
#include "nvhttp.h"
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QDateTime>
#include <QNetworkInterface>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QMutex>
#include <QUuid>

namespace EasyTier {
#ifdef Q_OS_MACOS
QByteArray keychainRead(const QString& account);
bool keychainWrite(const QString& account, const QByteArray& value);
bool keychainRemove(const QString& account);
#endif
namespace {
QMutex recordMutex;
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Context = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

QString settingsKey(const QString& uuid)
{
    return "easytier/" +
           QCryptographicHash::hash(uuid.toUtf8(), QCryptographicHash::Sha256).toHex();
}

QByteArray bindingFor(const Host& host)
{
    return QCryptographicHash::hash(host.uuid.toUtf8() + host.certificate.toDer() +
                                        IdentityManager::get()->getCertificate(),
                                    QCryptographicHash::Sha256);
}

#ifdef Q_OS_WIN
QByteArray protect(const Host& host, QByteArray bytes, bool encrypt)
{
    if (bytes.isEmpty() || host.certificate.isNull())
        return {};
    auto binding = bindingFor(host);
    DATA_BLOB entropy{ DWORD(binding.size()), reinterpret_cast<BYTE*>(binding.data()) };
    DATA_BLOB input{ DWORD(bytes.size()), reinterpret_cast<BYTE*>(bytes.data()) }, output{};
    BOOL ok = encrypt ? CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr,
                                         CRYPTPROTECT_UI_FORBIDDEN, &output)
                      : CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                                           CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!ok)
        return {};
    QByteArray result(reinterpret_cast<char*>(output.pbData), int(output.cbData));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}

#endif

bool save(const Host& host, const QJsonObject& record)
{
#ifdef Q_OS_MACOS
    return !host.certificate.isNull() &&
           keychainWrite(settingsKey(host.uuid),
                         bindingFor(host) + QJsonDocument(record).toJson(QJsonDocument::Compact));
#else
    auto data = protect(host, QJsonDocument(record).toJson(QJsonDocument::Compact), true);
    if (data.isEmpty())
        return false;
    QSettings settings;
    const auto key = settingsKey(host.uuid);
    const bool existed = settings.contains(key);
    const auto previous = settings.value(key);
    settings.setValue(key, data);
    settings.sync();
    if (settings.status() == QSettings::NoError)
        return true;
    // QSettings shares pending INI changes across instances even after sync fails.
    // Restore the old value before letting another reader observe the cache.
    if (existed)
        settings.setValue(key, previous);
    else
        settings.remove(key);
    settings.sync();
    return false;
#endif
}

QByteArray hexField(const QJsonObject& object, const char* field)
{
    auto hex = object.value(field).toString().toLatin1();
    auto raw = QByteArray::fromHex(hex);
    if (raw.size() != 32 || raw.toHex() != hex || raw == QByteArray(32, 0))
        return {};
    return raw;
}

bool validPeer(const QString& peer)
{
    QUrl uri(peer, QUrl::StrictMode);
    return peer.size() <= 512 && uri.isValid() &&
           (uri.scheme() == "udp" || uri.scheme() == "tcp") && !uri.host().isEmpty() &&
           uri.port() > 0 && uri.userInfo().isEmpty() && uri.path().isEmpty() && !uri.hasQuery() &&
           !uri.hasFragment();
}

bool validConfig(const QJsonObject& config)
{
    auto host = QHostAddress(config.value("host_virtual_ipv4").toString());
    auto client = QHostAddress(config.value("client_virtual_ipv4").toString());
    int port = config.value("http_port").toInt();
    const auto hostIp = host.toIPv4Address(), clientIp = client.toIPv4Address();
    const auto name = config.value("network_name").toString();
    static const QRegularExpression safeName(QStringLiteral("^[!-~]{1,128}\\z"));
    return config.value("version").toInt() == 1 && port >= 6 && port <= 65514 &&
           safeName.match(name).hasMatch() && !hexField(config, "host_public_key").isEmpty() &&
           host.protocol() == QAbstractSocket::IPv4Protocol &&
           client.protocol() == QAbstractSocket::IPv4Protocol && (hostIp >> 24) > 0 &&
           (hostIp >> 24) < 224 && !host.isLoopback() && (hostIp & 255) > 0 &&
           (hostIp & 255) < 255 && (clientIp & 255) > 0 && (clientIp & 255) < 255 &&
           hostIp != clientIp && host.isInSubnet(client, 24) &&
           validPeer(config.value("discovery_peer").toString());
}

QJsonObject json(QNetworkReply* reply)
{
    if (reply->bytesAvailable() > 4096)
        return {};
    return QJsonDocument::fromJson(reply->read(4096)).object();
}
}

static QJsonObject readRecordUnlocked(const Host& host)
{
#ifdef Q_OS_MACOS
    if (host.certificate.isNull())
        return {};
    const auto data = keychainRead(settingsKey(host.uuid));
    const auto binding = bindingFor(host);
    if (!data.startsWith(binding))
        return {};
    return QJsonDocument::fromJson(data.mid(binding.size())).object();
#else
    return QJsonDocument::fromJson(
               protect(host, QSettings().value(settingsKey(host.uuid)).toByteArray(), false))
        .object();
#endif
}

QJsonObject readRecord(const Host& host)
{
    QMutexLocker lock(&recordMutex);
    return readRecordUnlocked(host);
}

bool forget(const QString& uuid)
{
    QMutexLocker lock(&recordMutex);
#ifdef Q_OS_MACOS
    return keychainRemove(settingsKey(uuid));
#else
    QSettings settings;
    const auto key = settingsKey(uuid);
    const bool existed = settings.contains(key);
    const auto previous = settings.value(key);
    settings.remove(key);
    settings.sync();
    if (settings.status() == QSettings::NoError)
        return true;
    if (existed)
        settings.setValue(key, previous);
    settings.sync();
    return false;
#endif
}

bool onLan(const NvAddress& address)
{
    const QHostAddress ip(address.address());
    if (ip.isNull() || ip.isLoopback())
        return false;
    for (const auto& nic : QNetworkInterface::allInterfaces()) {
        if (!(nic.flags() & QNetworkInterface::IsUp) ||
            (nic.type() != QNetworkInterface::Ethernet && nic.type() != QNetworkInterface::Wifi))
            continue;
        for (const auto& entry : nic.addressEntries()) {
            if (entry.prefixLength() <= 0 || entry.ip().protocol() != ip.protocol() ||
                (ip.protocol() == QAbstractSocket::IPv4Protocol && entry.prefixLength() > 30))
                continue;
            if (ip.protocol() == QAbstractSocket::IPv6Protocol &&
                ip.isInSubnet(QHostAddress("fe80::"), 10) && entry.ip().scopeId() != ip.scopeId())
                continue;
            if (entry.ip() != ip && ip.isInSubnet(entry.ip(), entry.prefixLength()))
                return true;
        }
    }
    return false;
}

bool beginEnrollment(const Host& host, bool freshPairing)
{
    QMutexLocker lock(&recordMutex);
    Context ctx(EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr), EVP_PKEY_CTX_free);
    EVP_PKEY* raw = nullptr;
    if (!ctx || EVP_PKEY_keygen_init(ctx.get()) <= 0 || EVP_PKEY_keygen(ctx.get(), &raw) <= 0)
        return false;
    Key key(raw, EVP_PKEY_free);
    unsigned char secret[32];
    size_t len = sizeof(secret);
    if (EVP_PKEY_get_raw_private_key(key.get(), secret, &len) <= 0)
        return false;
    auto record = readRecordUnlocked(host);
    if (!record.contains("secret"))
        record.insert("secret", QString::fromLatin1(QByteArray((char*)secret, int(len)).toHex()));
    OPENSSL_cleanse(secret, sizeof(secret));
    record.remove("enrollmentError");
    record.insert("enrollmentId", QUuid::createUuid().toString(QUuid::WithoutBraces));
    record.insert("freshPairing", freshPairing);
    record.insert("until", double(QDateTime::currentSecsSinceEpoch() + 180));
    return save(host, record);
}

bool cancelEnrollment(const Host& host)
{
    QMutexLocker lock(&recordMutex);
    auto record = readRecordUnlocked(host);
    if (!record.contains("until"))
        return true;
    record.remove("until");
    record.remove("enrollmentId");
    return save(host, record);
}

bool canRefreshDiscovery(const QJsonObject& record)
{
    const qint64 deadline = qint64(record.value("until").toDouble());
    return !record.value("config").toObject().isEmpty() &&
           (deadline == 0 || deadline < QDateTime::currentSecsSinceEpoch());
}

EnrollmentResult syncEnrollment(const Host& host, NvHTTP& http, const QJsonObject& expectedRecord)
{
    EnrollmentResult result;
    auto record = readRecord(host);
    const auto cached = record.value("config").toObject();
    const bool refresh = canRefreshDiscovery(record);
    if (record != expectedRecord ||
        (!refresh && record.value("until").toDouble() < QDateTime::currentSecsSinceEpoch()) ||
        !onLan(http.address()))
        return result;
    auto secret = hexField(record, "secret");
    if (secret.isEmpty())
        return result;
    result.attempted = true;
    auto stoppedByHost = [&](QNetworkReply* reply) {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status != 403 && status != 404 && status != 503)
            return false;
        if (refresh)
            return true;
        QMutexLocker lock(&recordMutex);
        if (readRecordUnlocked(host) == record) {
            record.remove("until");
            record.insert("enrollmentError", status);
            result.recordSaved = save(host, record);
            result.credentialStoreError = !result.recordSaved;
        }
        return true;
    };
    std::unique_ptr<QNetworkReply> challengeReply(http.postEnrollment("challenge", {}));
    if (stoppedByHost(challengeReply.get()))
        return result;
    if ((refresh || !record.value("freshPairing").toBool()) &&
        challengeReply->rawHeader("X-EasyTier-Enrollment-Approval") != "1")
        return result;
    auto fields = json(challengeReply.get());
    auto challenge = hexField(fields, "challenge"),
         ephemeral = hexField(fields, "host_ephemeral_public_key");
    if (fields.value("version").toInt() != 1 || challenge.isEmpty() || ephemeral.isEmpty())
        return result;
    Key device(EVP_PKEY_new_raw_private_key(
                   EVP_PKEY_X25519, nullptr,
                   reinterpret_cast<const unsigned char*>(secret.constData()), 32),
               EVP_PKEY_free);
    Key peer(EVP_PKEY_new_raw_public_key(
                 EVP_PKEY_X25519, nullptr,
                 reinterpret_cast<const unsigned char*>(ephemeral.constData()), 32),
             EVP_PKEY_free);
    Context ctx(EVP_PKEY_CTX_new(device.get(), nullptr), EVP_PKEY_CTX_free);
    size_t publicLen = 32, sharedLen = 32;
    QByteArray pub(32, 0), shared(32, 0);
    if (!device || !peer || !ctx || EVP_PKEY_derive_init(ctx.get()) <= 0 ||
        EVP_PKEY_derive_set_peer(ctx.get(), peer.get()) <= 0 ||
        EVP_PKEY_derive(ctx.get(), reinterpret_cast<unsigned char*>(shared.data()), &sharedLen) <=
            0 ||
        EVP_PKEY_get_raw_public_key(device.get(), reinterpret_cast<unsigned char*>(pub.data()),
                                    &publicLen) <= 0)
        return result;
    static const char label[] = "SUNSHINE-VPLUS-LAN-ENROLL-V1";
    auto proof = QMessageAuthenticationCode::hash(QByteArray(label, sizeof(label)) + challenge +
                                                      ephemeral + pub,
                                                  shared, QCryptographicHash::Sha256);
    std::unique_ptr<QNetworkReply> response(
        http.postEnrollment("complete", { { "version", 1 },
                                          { "challenge", QString::fromLatin1(challenge.toHex()) },
                                          { "client_public_key", QString::fromLatin1(pub.toHex()) },
                                          { "proof", QString::fromLatin1(proof.toHex()) } }));
    if (stoppedByHost(response.get()))
        return result;
    if (response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 409) {
        auto code = QString::fromLatin1(response->rawHeader("X-EasyTier-Approval-Code"));
        static const QRegularExpression valid("^[0-9a-f]{8}\\z");
        if (!refresh && valid.match(code).hasMatch())
            result.approvalCode = code;
        return result;
    }
    auto config = json(response.get());
    if (!validConfig(config) ||
        (refresh && config.value("host_public_key") != cached.value("host_public_key")))
        return result;
    QJsonArray peers;
    for (const auto& header : response->rawHeaderPairs()) {
        if (header.first.compare("X-EasyTier-Discovery-Peer", Qt::CaseInsensitive) != 0)
            continue;
        for (const auto& value : header.second.split(',')) {
            auto uri = QString::fromLatin1(value.trimmed());
            if (validPeer(uri) && uri != config.value("discovery_peer").toString() &&
                !peers.contains(uri) && peers.size() < 8)
                peers.append(uri);
        }
    }
    config.insert("backups", peers);
    QMutexLocker lock(&recordMutex);
    if (readRecordUnlocked(host) != record)
        return result;
    if (refresh) {
        // Discovery changes do not rotate host keys or alter the existing grant.
        auto updated = cached;
        updated.insert("discovery_peer", config.value("discovery_peer"));
        updated.insert("backups", peers);
        if (updated == cached) {
            result.syncSucceeded = true;
            return result;
        }
        config = updated;
    }
    record.insert("config", config);
    record.insert("public", QString::fromLatin1(pub.toHex()));
    record.remove("until");
    if (!save(host, record)) {
        result.credentialStoreError = true;
        return result;
    }
    result.recordSaved = true;
    result.syncSucceeded = refresh;
    return result;
}
}
