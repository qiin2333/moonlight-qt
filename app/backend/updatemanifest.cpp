#include "updatemanifest.h"

#include <QDebug>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QOperatingSystemVersion>
#include <QRegularExpression>
#include <QUrl>
#include <QVersionNumber>

#include <cmath>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

namespace {

// 清单只有几 KB。超出的当作畸形响应，不去解析。
const int kMaxEnvelopeBytes = 256 * 1024;

// 轮换密钥：把新证书加进 app/resources.qrc，在这里和 trustedKeys() 各加一行，
// 发一版之后再移除旧的。
const char kUpdateSigningCertResource[] = ":/data/qt-update-signing.pem";

bool isVersionString(const QString& text)
{
    static const QRegularExpression pattern("^[vV]?\\d+\\.\\d+\\.\\d+$");
    return pattern.match(text).hasMatch();
}

// os_min 是系统版本：macOS 用产品版本（15.2），Windows 用市场版本（10/11）
// 或带 build 号的 10.0.<build>。段数不固定，格式校验只要求是数字段。
bool isOsVersionString(const QString& text)
{
    static const QRegularExpression pattern("^\\d+(\\.\\d+){0,3}$");
    return pattern.match(text).hasMatch();
}

bool isHttpsUrl(const QString& text)
{
    const QUrl url(text);
    return url.scheme() == QStringLiteral("https") && !url.host().isEmpty();
}

// 只接受规范 base64：QByteArray::fromBase64() 会放过非法字符，
// 那样同一份签名就能有多种写法。
bool isBase64(const QString& text)
{
    static const QRegularExpression pattern(
        "^(?:[A-Za-z0-9+/]{4})*(?:[A-Za-z0-9+/]{2}==|[A-Za-z0-9+/]{3}=)?$");
    return !text.isEmpty() && pattern.match(text).hasMatch();
}

// 比较系统版本前先去掉尾部的 0 段：Windows 11 的 productVersion() 是 "11"，
// 清单里写 "11.0"，不归一的话 11 < 11.0 会把本可用的更新压掉。
QVersionNumber normalizedOsVersion(const QString& text)
{
    const QVersionNumber version = QVersionNumber::fromString(text.trimmed());
    QVector<int> segments = version.segments();
    while (segments.size() > 1 && segments.last() == 0) {
        segments.removeLast();
    }
    return segments.isEmpty() ? QVersionNumber() : QVersionNumber(segments);
}

QString stringValue(const QJsonObject& object, const char* name)
{
    const QJsonValue value = object.value(name);
    return value.isString() ? value.toString() : QString();
}

QString readResource(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Update signing certificate is missing:" << path;
        return QString();
    }
    return QString::fromLatin1(file.readAll());
}

// 从 PEM 证书里取出公钥，调用方负责 EVP_PKEY_free()。
EVP_PKEY* publicKeyOf(const QString& certificatePem)
{
    const QByteArray pem = certificatePem.toLatin1();
    // OpenSSL 1.1 之前的 BIO_new_mem_buf() 参数不声明为 const
    BIO* bio =
        pem.isEmpty() ? nullptr : BIO_new_mem_buf(const_cast<char*>(pem.constData()), pem.size());
    X509* certificate =
        bio != nullptr ? PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
    EVP_PKEY* key = certificate != nullptr ? X509_get_pubkey(certificate) : nullptr;

    if (certificate != nullptr) {
        X509_free(certificate);
    }
    if (bio != nullptr) {
        BIO_free(bio);
    }
    return key;
}

// 清单的签名是 RSA-SHA256（PKCS#1 v1.5），签的是 payload 解码后的原始字节。
// 这里只用 EVP_VerifyInit_ex 这一组接口：Steam Link SDK 带的 OpenSSL 是 1.0.x，
// 也有它们。
bool verifySignature(EVP_PKEY* key, const QByteArray& payload, const QByteArray& signature)
{
    EVP_MD_CTX* context = EVP_MD_CTX_create();
    bool valid =
        context != nullptr && EVP_PKEY_id(key) == EVP_PKEY_RSA &&
        EVP_VerifyInit_ex(context, EVP_sha256(), nullptr) == 1 &&
        EVP_VerifyUpdate(context, payload.constData(), static_cast<unsigned int>(payload.size())) ==
            1 &&
        EVP_VerifyFinal(context, reinterpret_cast<const unsigned char*>(signature.constData()),
                        static_cast<unsigned int>(signature.size()), key) == 1;

    if (context != nullptr) {
        EVP_MD_CTX_destroy(context);
    }
    return valid;
}

bool readAsset(const QJsonObject& object, UpdateManifest::Asset& asset)
{
    const QJsonValue name = object.value("name");
    const QJsonValue size = object.value("size");
    const QJsonValue sha256 = object.value("sha256");
    const QJsonValue url = object.value("url");
    const QJsonValue osMin = object.value("os_min");

    static const QRegularExpression sha256Pattern("^[0-9a-f]{64}$");
    const double sizeValue = size.isDouble() ? size.toDouble() : 0;
    if (!name.isString() || name.toString().isEmpty() || sizeValue < 1 || sizeValue > 1e12 ||
        std::floor(sizeValue) != sizeValue || !sha256.isString() ||
        !sha256Pattern.match(sha256.toString()).hasMatch() || !url.isString() ||
        !isHttpsUrl(url.toString()) ||
        (!osMin.isUndefined() && (!osMin.isString() || !isOsVersionString(osMin.toString())))) {
        return false;
    }

    asset.name = name.toString();
    asset.size = static_cast<qint64>(sizeValue);
    asset.sha256 = sha256.toString();
    asset.url = url.toString();
    asset.osMin = osMin.isUndefined() ? QString() : osMin.toString();
    return true;
}

bool parsePayload(const QByteArray& payload, const QString& assetKey,
                  UpdateManifest::Manifest& manifest)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }
    const QJsonObject object = document.object();

    const QJsonValue schema = object.value("schema");
    if (!schema.isDouble() || schema.toDouble() != UpdateManifest::kSchema) {
        return false;
    }

    QString version = stringValue(object, "version");
    if (!isVersionString(version)) {
        return false;
    }
    if (!version.at(0).isDigit()) {
        version.remove(0, 1);
    }
    manifest.version = version;

    manifest.notesUrl = stringValue(object, "notes_url");
    if (!isHttpsUrl(manifest.notesUrl)) {
        return false;
    }

    // published_at 只用于展示，缺了也不影响
    const QJsonValue publishedAt = object.value("published_at");
    if (!publishedAt.isUndefined() && !publishedAt.isString()) {
        return false;
    }
    manifest.publishedAt = stringValue(object, "published_at");

    // 每个条目都要合法，不认识的条目名和字段忽略
    const QJsonValue assets = object.value("assets");
    if (!assets.isObject()) {
        return false;
    }
    const QJsonObject assetsObject = assets.toObject();
    if (assetsObject.isEmpty()) {
        return false;
    }
    for (auto it = assetsObject.constBegin(); it != assetsObject.constEnd(); ++it) {
        UpdateManifest::Asset asset;
        if (!it.value().isObject() || !readAsset(it.value().toObject(), asset)) {
            return false;
        }
        if (it.key() == assetKey) {
            manifest.asset = asset;
        }
    }
    return true;
}

} // namespace

QVector<UpdateManifest::TrustedKey> UpdateManifest::trustedKeys()
{
    static const QVector<TrustedKey> keys = {
        { QStringLiteral("qt-update-2026"), readResource(kUpdateSigningCertResource) },
    };
    return keys;
}

QString UpdateManifest::platformForThisBuild()
{
#if defined(Q_OS_WIN32)
    return QStringLiteral("windows");
#elif defined(Q_OS_DARWIN)
    return QStringLiteral("macos");
#elif defined(STEAM_LINK)
    return QStringLiteral("steamlink");
#elif defined(APP_IMAGE)
    return QStringLiteral("linux");
#else
    return QString();
#endif
}

QString UpdateManifest::assetKeyFor(const QString& platform, const QString& arch,
                                    bool portableInstall)
{
    QString architecture = arch.toLower();
    if (architecture == QStringLiteral("arm64")) {
        architecture = QStringLiteral("aarch64");
    }

    if (platform == QStringLiteral("windows")) {
        if (architecture == QStringLiteral("x86_64")) {
            return portableInstall ? QStringLiteral("win-x86_64-portable")
                                   : QStringLiteral("win-x86_64-setup");
        }
        // ARM64 Windows 只有便携版
        if (architecture == QStringLiteral("aarch64")) {
            return QStringLiteral("win-aarch64-portable");
        }
    } else if (platform == QStringLiteral("macos")) {
        return QStringLiteral("macos-universal");
    } else if (platform == QStringLiteral("linux")) {
        if (architecture == QStringLiteral("x86_64")) {
            return QStringLiteral("linux-x86_64-appimage");
        }
        if (architecture == QStringLiteral("aarch64")) {
            return QStringLiteral("linux-aarch64-appimage");
        }
    } else if (platform == QStringLiteral("steamlink")) {
        return QStringLiteral("steamlink");
    }

    return QString();
}

UpdateManifest::Status UpdateManifest::parse(const QByteArray& envelope,
                                             const QVector<TrustedKey>& trustedKeys,
                                             const QString& assetKey, Manifest& manifest)
{
    manifest = Manifest();
    if (envelope.size() > kMaxEnvelopeBytes) {
        return Status::Malformed;
    }

    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(envelope, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return Status::Malformed;
    }
    const QJsonObject object = document.object();

    const QString keyId = stringValue(object, "key_id");
    const QString payloadBase64 = stringValue(object, "payload");
    const QString signatureBase64 = stringValue(object, "signature");
    if (keyId.isEmpty() || !isBase64(payloadBase64) || !isBase64(signatureBase64)) {
        return Status::Malformed;
    }

    const TrustedKey* key = nullptr;
    for (const TrustedKey& candidate : trustedKeys) {
        if (candidate.keyId == keyId) {
            key = &candidate;
            break;
        }
    }
    if (key == nullptr) {
        return Status::UntrustedKey;
    }

    if (key == nullptr) {
        return Status::UntrustedKey;
    }

    const QByteArray payload = QByteArray::fromBase64(payloadBase64.toLatin1());
    const QByteArray signature = QByteArray::fromBase64(signatureBase64.toLatin1());

    EVP_PKEY* publicKey = publicKeyOf(key->certificatePem);
    if (publicKey == nullptr) {
        qWarning() << "Update signing certificate for key" << keyId << "could not be loaded";
        return Status::UntrustedKey;
    }
    const bool verified = verifySignature(publicKey, payload, signature);
    EVP_PKEY_free(publicKey);
    if (!verified) {
        return Status::BadSignature;
    }

    // 验签通过才算见过 payload 的内容，之前不往 manifest 里写东西。
    Manifest parsed;
    if (!parsePayload(payload, assetKey, parsed)) {
        return Status::Malformed;
    }
    manifest = parsed;
    return Status::Valid;
}

bool UpdateManifest::osMeetsMinimum(const QString& osMin, const QString& osVersion)
{
    if (osMin.isEmpty() || osVersion.isEmpty()) {
        return true;
    }

    const QVersionNumber minimum = normalizedOsVersion(osMin);
    if (minimum.isNull()) {
        return true;
    }

#if defined(Q_OS_WIN32)
    // productVersion() 在 Windows 上只有市场版本（10/11），带 build 号的 os_min
    // （10.0.<build>，或 11.x.<build>）改按 RtlGetVersion 的 10.0.<build> 比较：
    // Windows 11 从构建号 22000 起，先把 11.x.<build> 映射成 10.0.<build> 再比。
    if (minimum.segmentCount() >= 3) {
        const QOperatingSystemVersion os = QOperatingSystemVersion::current();
        if (os.majorVersion() == 10) {
            const QVersionNumber currentBuild(10, os.minorVersion(), os.microVersion());
            const QVersionNumber minimumBuild = minimum.majorVersion() >= 11
                                                    ? QVersionNumber(10, 0, minimum.segmentAt(2))
                                                    : minimum;
            return QVersionNumber::compare(currentBuild, minimumBuild) >= 0;
        }
    }
#endif

    // 探测不到系统版本（比如 QSysInfo 返回 "unknown"）时放行，按满足处理
    const QVersionNumber current = normalizedOsVersion(osVersion);
    if (current.isNull()) {
        return true;
    }
    return QVersionNumber::compare(current, minimum) >= 0;
}
