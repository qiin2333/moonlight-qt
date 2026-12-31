#include "easytier.h"
#include "identitymanager.h"
#include "nvhttp.h"
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif
#include <openssl/rand.h>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QMutex>

namespace EasyTier {
#ifdef Q_OS_MACOS
QByteArray keychainRead(const QString& account);
bool keychainWrite(const QString& account, const QByteArray& value);
bool keychainRemove(const QString& account);
#endif
namespace {
QMutex recordMutex;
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

QJsonObject json(QNetworkReply* reply)
{
    if (reply->bytesAvailable() > 4096)
        return {};
    return parseMessage(reply->read(4096));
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

static bool forgetUnlocked(const QString& uuid)
{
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
    return HostRoute::onLink(address);
}

bool forget(const QString& uuid)
{
    QMutexLocker lock(&recordMutex);
    return forgetUnlocked(uuid);
}

EnrollmentResult syncEnrollment(const Host& host, NvHTTP& http, const QJsonObject& expectedRecord,
                                Registration* registration)
{
    const bool refresh = !registration;
    const auto cached = expectedRecord.value("config").toObject();
    auto current = [&] {
        return registration ? registration->current() : onLan(http.address());
    };
    if (!current() || host.certificate.isNull() || host.certificate != http.serverCert() ||
        (refresh && cached.isEmpty()) || readRecord(host) != expectedRecord)
        return { Status::Invalid };

    std::unique_ptr<QNetworkReply> challengeReply(http.postEnrollment("challenge", {}));
    const int challengeStatus =
        challengeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (challengeStatus != 200 ||
        challengeReply->rawHeader("X-EasyTier-Enrollment-Approval") != "1")
        return { Status::Unavailable };
    auto secret = hexField(expectedRecord, "secret");
    if (secret.isEmpty()) {
        if (refresh)
            return { Status::Invalid };
        if (registration->proofKey.isEmpty()) {
            QByteArray key(32, 0);
            if (RAND_bytes(reinterpret_cast<unsigned char*>(key.data()), 32) != 1)
                return { Status::Invalid };
            registration->proofKey = key;
        }
        secret = registration->proofKey;
    }
    const auto proof = enrollmentProof(json(challengeReply.get()), secret);
    if (proof.isEmpty() || !current())
        return { Status::Invalid };
    std::unique_ptr<QNetworkReply> response(http.postEnrollment("complete", proof, refresh));
    if (!current())
        return { Status::Invalid };
    const auto status = response->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto config = json(response.get());
    if (refresh && revoked(status, config)) {
        QMutexLocker lock(&recordMutex);
        if (readRecordUnlocked(host) != expectedRecord)
            return { Status::Invalid };
        return { forgetUnlocked(host.uuid) ? Status::Revoked : Status::Storage };
    }
    if (!refresh && status == 409) {
        const auto code = QString::fromLatin1(response->rawHeader("X-EasyTier-Approval-Code"));
        static const QRegularExpression valid("^[0-9a-f]{8}\\z");
        if (valid.match(code).hasMatch())
            return { Status::Approval, code };
    }
    if (status != 200)
        return { status == 403 ? Status::Rejected : Status::Unavailable };
    if (!validConfig(config))
        return { Status::Invalid };
    if ((!cached.isEmpty() && config.value("host_public_key") != cached.value("host_public_key")) ||
        (registration && !matchesInvitation(config, registration->invitation)))
        return { Status::Identity };

    // The proof identity is stable. The tunnel key pair is assigned by Foundation.
    const QJsonObject record{ { "secret", QString::fromLatin1(secret.toHex()) },
                              { "config", config } };
    if (!current())
        return { Status::Invalid };
    QMutexLocker lock(&recordMutex);
    // Deletion cancels the invitation before taking recordMutex to forget it.
    // Never call current() here: it acquires the manager and host locks.
    if (readRecordUnlocked(host) != expectedRecord ||
        (registration && registration->cancelled.load()))
        return { Status::Invalid };
    if (record != expectedRecord && !save(host, record))
        return { Status::Storage };
    return { Status::Saved };
}
}
