#include "easytierprotocol.h"

#include <QJsonArray>
#include <QMessageAuthenticationCode>
#include <QJsonDocument>
#include <QHostAddress>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <openssl/evp.h>
#include <memory>

namespace EasyTier {
namespace {
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Context = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

bool validKeys(const QJsonObject& config)
{
    auto secret = hexField(config, "client_private_key");
    const auto pub = hexField(config, "client_public_key");
    const auto host = hexField(config, "host_public_key");
    if (secret.isEmpty() || pub.isEmpty() || host.isEmpty() || pub == host)
        return false;
    Key local(EVP_PKEY_new_raw_private_key(
                  EVP_PKEY_X25519, nullptr,
                  reinterpret_cast<const unsigned char*>(secret.constData()), 32),
              EVP_PKEY_free);
    OPENSSL_cleanse(secret.data(), 32);
    Key peer(EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr,
                                         reinterpret_cast<const unsigned char*>(host.constData()),
                                         32),
             EVP_PKEY_free);
    if (!local || !peer)
        return false;
    unsigned char raw[32];
    size_t len = sizeof(raw);
    if (EVP_PKEY_get_raw_public_key(local.get(), raw, &len) != 1 || len != 32 ||
        CRYPTO_memcmp(pub.constData(), raw, 32) != 0)
        return false;
    // Also reject unusable host keys before starting the network core.
    Context ctx(EVP_PKEY_CTX_new(local.get(), nullptr), EVP_PKEY_CTX_free);
    const bool ok = ctx && EVP_PKEY_derive_init(ctx.get()) == 1 &&
                    EVP_PKEY_derive_set_peer(ctx.get(), peer.get()) == 1 &&
                    EVP_PKEY_derive(ctx.get(), raw, &len) == 1;
    OPENSSL_cleanse(raw, sizeof(raw));
    return ok;
}

bool validPeers(const QJsonArray& peers)
{
    if (peers.isEmpty() || peers.size() > 3)
        return false;
    QSet<QUrl> seen;
    static const QRegularExpression pattern(QStringLiteral("^(?:tcp|udp)://[!-~]+:[0-9]{1,5}\\z"));
    for (const auto& value : peers) {
        const QString text = value.toString();
        const QUrl uri(text, QUrl::StrictMode);
        if (text.size() > 512 || !pattern.match(text).hasMatch() || text.contains('@') ||
            !uri.isValid() || uri.host().isEmpty() || uri.port() <= 0 || !uri.path().isEmpty() ||
            uri.hasQuery() || uri.hasFragment() || seen.contains(uri))
            return false;
        seen.insert(uri);
    }
    return true;
}
}

QByteArray hexField(const QJsonObject& object, const char* field)
{
    const auto hex = object.value(field).toString().toLatin1();
    const auto raw = QByteArray::fromHex(hex);
    if (raw.size() != 32 || raw.toHex() != hex || raw == QByteArray(32, 0))
        return {};
    return raw;
}

QJsonObject parseMessage(const QByteArray& bytes)
{
    if (bytes.size() > 4096 || QString::fromUtf8(bytes).toUtf8() != bytes)
        return {};
    // QJsonDocument silently merges duplicate keys. These messages only allow
    // one nested object (config), string arrays and integer numbers.
    int members = 0;
    bool quoted = false, escaped = false;
    for (char c : bytes) {
        if (escaped)
            escaped = false;
        else if (quoted && c == '\\')
            escaped = true;
        else if (c == '"')
            quoted = !quoted;
        else if (!quoted && c == ':')
            ++members;
        else if (!quoted && (c == '.' || c == 'e' || c == 'E'))
            return {};
    }
    const auto object = QJsonDocument::fromJson(bytes).object();
    if (members != object.size() + object.value("config").toObject().size())
        return {};
    return object;
}

QJsonObject enrollmentProof(const QJsonObject& fields, const QByteArray& secret)
{
    const auto challenge = hexField(fields, "challenge");
    const auto ephemeral = hexField(fields, "host_ephemeral_public_key");
    if (fields.size() != 4 || fields.value("version").toInt() != 1 ||
        fields.value("peer_list_version").toInt() != 1 || challenge.isEmpty() ||
        ephemeral.isEmpty() || secret.size() != 32 || secret == QByteArray(32, 0))
        return {};
    Key device(EVP_PKEY_new_raw_private_key(
                   EVP_PKEY_X25519, nullptr,
                   reinterpret_cast<const unsigned char*>(secret.constData()), 32),
               EVP_PKEY_free);
    Key peer(EVP_PKEY_new_raw_public_key(
                 EVP_PKEY_X25519, nullptr,
                 reinterpret_cast<const unsigned char*>(ephemeral.constData()), 32),
             EVP_PKEY_free);
    if (!device || !peer)
        return {};
    Context ctx(EVP_PKEY_CTX_new(device.get(), nullptr), EVP_PKEY_CTX_free);
    size_t publicLen = 32, sharedLen = 32;
    QByteArray pub(32, 0), shared(32, 0);
    if (!ctx || EVP_PKEY_derive_init(ctx.get()) <= 0 ||
        EVP_PKEY_derive_set_peer(ctx.get(), peer.get()) <= 0 ||
        EVP_PKEY_derive(ctx.get(), reinterpret_cast<unsigned char*>(shared.data()), &sharedLen) <=
            0 ||
        EVP_PKEY_get_raw_public_key(device.get(), reinterpret_cast<unsigned char*>(pub.data()),
                                    &publicLen) <= 0)
        return {};
    static const char label[] = "SUNSHINE-VPLUS-LAN-ENROLL-V1";
    auto proof = QMessageAuthenticationCode::hash(QByteArray(label, sizeof(label)) + challenge +
                                                      ephemeral + pub,
                                                  shared, QCryptographicHash::Sha256);
    OPENSSL_cleanse(shared.data(), size_t(shared.size()));
    return { { "version", 1 },
             { "challenge", QString::fromLatin1(challenge.toHex()) },
             { "client_public_key", QString::fromLatin1(pub.toHex()) },
             { "proof", QString::fromLatin1(proof.toHex()) } };
}

bool validConfig(const QJsonObject& config)
{
    // NoTUN forwards through loopback. Virtual addresses only need to be
    // consistent within this overlay, even if a local NIC uses the same /24.
    const auto hostText = config.value("host_virtual_ipv4").toString();
    const auto clientText = config.value("client_virtual_ipv4").toString();
    const QHostAddress host(hostText), client(clientText);
    const int port = config.value("http_port").toInt();
    const auto ip = host.toIPv4Address(), other = client.toIPv4Address();
    static const QRegularExpression name(QStringLiteral("^[!-~]{1,128}\\z"));
    return config.size() == 9 && config.value("version").toInt() == 1 && port >= 6 &&
           port <= 65514 && name.match(config.value("network_name").toString()).hasMatch() &&
           host.protocol() == QAbstractSocket::IPv4Protocol && host.toString() == hostText &&
           client.protocol() == QAbstractSocket::IPv4Protocol && client.toString() == clientText &&
           (ip >> 24) > 0 && (ip >> 24) < 224 && !host.isLoopback() && (ip & 255) == 1 &&
           (other & 255) > 1 && (other & 255) < 255 && host.isInSubnet(client, 24) &&
           validPeers(config.value("discovery_peers").toArray()) && validKeys(config);
}

InviteError parseInvitation(const QString& input, qint64 now, Invitation& invitation)
{
    static const QString prefix = QStringLiteral("moonlight://remote-connect#");
    static const QRegularExpression uuidPattern(
        QStringLiteral("^[a-fA-F0-9]{8}(-[a-fA-F0-9]{4}){3}-[a-fA-F0-9]{12}\\z"));
    if (!input.startsWith(prefix) || input.size() > 5600)
        return InviteError::Invalid;
    const auto encoded = input.mid(prefix.size()).toLatin1();
    auto bytes = QByteArray::fromBase64(encoded, QByteArray::Base64UrlEncoding);
    if (bytes.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals) != encoded)
        return InviteError::Invalid;
    const auto object = parseMessage(bytes);
    OPENSSL_cleanse(bytes.data(), size_t(bytes.size()));
    const QString uuid = object.value("host_uuid").toString();
    const auto config = object.value("config").toObject();
    const auto expiry = object.value("expires_at").toDouble(-1);
    if (object.size() != 3 || !uuidPattern.match(uuid).hasMatch() || expiry < 0 ||
        !validConfig(config))
        return InviteError::Invalid;
    if (expiry <= now)
        return InviteError::Expired;
    if (expiry > now + 330)
        return InviteError::Clock;
    invitation = { uuid, qint64(expiry), config };
    return InviteError::None;
}

bool matchesInvitation(const QJsonObject& config, const Invitation& invitation)
{
    for (const char* field :
         { "network_name", "host_public_key", "host_virtual_ipv4", "http_port" })
        if (config.value(field) != invitation.config.value(field))
            return false;
    return config.value("client_public_key") != invitation.config.value("client_public_key");
}

bool revoked(int status, const QJsonObject& body)
{
    return status == 410 && body.size() == 1 && body.value("error") == "enrollment_revoked";
}
}
