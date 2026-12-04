#pragma once

// update_manifest 和 update_feed 两个测试共用的造清单工具。
// 密钥在 tests/update_manifest/fixtures/，是公开的测试素材，只能用来测试。

#include "backend/updatemanifest.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

namespace ManifestTest {

const char kKeyId[] = "qt-update-2026";
const char kOtherKeyId[] = "qt-update-test-other";
const char kMacAsset[] = "Moonlight-VPlus-6.5.12-universal.dmg";

inline QByteArray fixture(const char* name)
{
    QFile file(QStringLiteral(":/update-manifest-test/") + QString::fromLatin1(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// 独立于被测代码的签名实现，用来造出各种带有效签名的清单。
inline QByteArray signWith(const char* keyFile, const QByteArray& payload)
{
    const QByteArray privateKeyPem = fixture(keyFile);
    BIO* bio = BIO_new_mem_buf(privateKeyPem.constData(), privateKeyPem.size());
    EVP_PKEY* key =
        bio != nullptr ? PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr) : nullptr;
    if (bio != nullptr) {
        BIO_free(bio);
    }
    if (key == nullptr) {
        return QByteArray();
    }

    EVP_MD_CTX* context = EVP_MD_CTX_create();
    QByteArray signature(1024, 0);
    unsigned int signatureLength = 0;
    const bool signedOk =
        context != nullptr && EVP_SignInit_ex(context, EVP_sha256(), nullptr) == 1 &&
        EVP_SignUpdate(context, payload.constData(), static_cast<unsigned int>(payload.size())) ==
            1 &&
        EVP_SignFinal(context, reinterpret_cast<unsigned char*>(signature.data()), &signatureLength,
                      key) == 1;
    if (context != nullptr) {
        EVP_MD_CTX_destroy(context);
    }
    EVP_PKEY_free(key);

    return signedOk ? signature.left(static_cast<int>(signatureLength)) : QByteArray();
}

inline QByteArray sign(const QByteArray& payload)
{
    return signWith("signing-key.pem", payload);
}

inline QVector<UpdateManifest::TrustedKey> trustTable()
{
    return {
        { QString::fromLatin1(kKeyId), QString::fromLatin1(fixture("signing-cert.pem")) },
        { QString::fromLatin1(kOtherKeyId), QString::fromLatin1(fixture("other-cert.pem")) },
    };
}

// 信封：payload 和 signature 都给原始字节，base64 和 JSON 在这里做
inline QByteArray envelope(const QByteArray& payload, const char* keyId,
                           const QByteArray& signature)
{
    return QJsonDocument(QJsonObject{
                             { "key_id", keyId },
                             { "payload", QString::fromLatin1(payload.toBase64()) },
                             { "signature", QString::fromLatin1(signature.toBase64()) },
                         })
        .toJson(QJsonDocument::Compact);
}

inline QByteArray payloadBytes(const QJsonObject& payload)
{
    return QJsonDocument(payload).toJson(QJsonDocument::Compact);
}

inline QByteArray signedPayload(const QJsonObject& payload, const char* keyId = kKeyId,
                                const char* keyFile = "signing-key.pem")
{
    const QByteArray bytes = payloadBytes(payload);
    return envelope(bytes, keyId, signWith(keyFile, bytes));
}

// 条目的内容随名字变，测试里可以据此认出拿到的是哪一份
inline QString contentDigest(const QString& name)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256).toHex());
}

inline QString assetNameFor(const QString& version)
{
    return QStringLiteral("Moonlight-VPlus-%1-universal.dmg").arg(version);
}

// 一份指定版本的最小清单：只有 macOS 条目，条目的名字、地址和摘要都带着版本号
inline QJsonObject payloadForVersion(const QString& version)
{
    const QString name = assetNameFor(version);
    return QJsonObject{
        { "schema", 1 },
        { "version", version },
        { "published_at", "2026-12-03T06:29:14Z" },
        { "notes_url", "https://github.com/qiin2333/moonlight-qt/releases/tag/v" + version },
        { "assets",
          QJsonObject{
              { "macos-universal",
                QJsonObject{
                    { "name", name },
                    { "size", 107939906 },
                    { "sha256", contentDigest(name) },
                    { "url", "https://github.com/qiin2333/moonlight-qt/releases/download/v" +
                                 version + "/" + name },
                } } } },
    };
}

inline QByteArray manifest(const QString& version)
{
    return signedPayload(payloadForVersion(version));
}

} // namespace ManifestTest
