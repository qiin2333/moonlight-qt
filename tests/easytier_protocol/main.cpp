#include "easytierprotocol.h"
#include "streamquality.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

using namespace EasyTier;

class InvitationTest : public QObject
{
    Q_OBJECT

    // Public RFC 7748 test vectors, never a device key.
    const QJsonObject config{
        { "version", 1 },
        { "network_name", "test" },
        { "host_public_key", "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f" },
        { "client_private_key",
          "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a" },
        { "client_public_key", "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a" },
        { "host_virtual_ipv4", "10.30.40.1" },
        { "client_virtual_ipv4", "10.30.40.254" },
        { "discovery_peers", QJsonArray{ "udp://a.example:11010", "tcp://[2001:db8::3]:22" } },
        { "http_port", 47989 }
    };

    QString link() const
    {
        const QJsonObject envelope{ { "host_uuid", "12345678-1234-1234-1234-123456789abc" },
                                    { "expires_at", 1000 },
                                    { "config", config } };
        return "moonlight://remote-connect#" +
               QJsonDocument(envelope)
                   .toJson(QJsonDocument::Compact)
                   .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    }

private slots:
    void streamQuality()
    {
        using namespace StreamQuality;
        QJsonObject probe{ { "version", 1 },
                           { "endpoint", "/api/network/probe" },
                           { "minBytes", 1024 },
                           { "maxBytes", MaxBytes * 2 } };
        const auto limits = Limits::parse({ { "version", 1 }, { "bandwidthProbe", probe } });
        QCOMPARE(limits.first(), 128 * 1024);
        QCOMPARE(limits.followUp(1) + limits.first(), MaxBytes);
        QCOMPARE(limits.followUp(500000000), 256 * 1024);
        QCOMPARE(limits.followUp(1000000000), 0);
        QCOMPARE(limits.followUp(0), 0);
        probe["endpoint"] = "/other";
        const auto invalid = Limits::parse({ { "version", 1 }, { "bandwidthProbe", probe } });
        QCOMPARE(invalid.maximum, 0);
        const auto result = measurement({ 999, 10, 16, 10 }, 1000000, 100000000);
        QCOMPARE(result.value("latency").toDouble(), 12.);
        QCOMPARE(result.value("jitter").toDouble(), 6.);
        QCOMPARE(result.value("grade").toInt(), 3);
        QVERIFY(measurement({}, MaxBytes + 1, 1).isEmpty());
        const Limits small{ 8192, 8192 };
        QCOMPARE(small.followUp(10000000), 0);
        Transfers transfers;
        transfers.add(small.first(), small.first(), 10000000, 10000000);
        const auto oneRead =
            measurement({ 99, 10, 10, 10 }, transfers.bytes(), transfers.durationNs());
        QCOMPARE(oneRead.value("mbps").toDouble(), 6.5536);
        QCOMPARE(oneRead.value("grade").toInt(), 0);
        transfers.add(131072, 65536, 100000000, 110000000);
        QCOMPARE(transfers.bytes(), 65536);
        QCOMPARE(transfers.durationNs(), 10000000LL);
        transfers.add(32768, 16384, 20000000, 25000000);
        QCOMPARE(transfers.bytes(), 81920);
        QCOMPARE(transfers.durationNs(), 15000000LL);
    }
    void invitation()
    {
        Invitation invite;
        QCOMPARE(parseInvitation(link(), 670, invite), InviteError::None);
        QCOMPARE(invite.config, config);
        QCOMPARE(parseInvitation(link(), 669, invite), InviteError::Clock);
        QCOMPARE(parseInvitation(link(), 1000, invite), InviteError::Expired);
        QCOMPARE(parseInvitation(link() + "=", 700, invite), InviteError::Invalid);
        QCOMPARE(parseInvitation(link().replace("remote-connect", "pair"), 700, invite),
                 InviteError::Invalid);
        QCOMPARE(parseInvitation(link() + QString(5601, 'a'), 700, invite), InviteError::Invalid);
    }

    void strictObject()
    {
        QVERIFY(parseMessage("{\"config\":{\"version\":1,\"version\":1}}").isEmpty());
        QVERIFY(parseMessage("{\"k\":1,\"\\u006b\":2}").isEmpty());
        QVERIFY(parseMessage("{\"version\":1.0}").isEmpty());
        QVERIFY(parseMessage("{\"version\":1e0}").isEmpty());
        QVERIFY(parseMessage("{\"version\":1}[]").isEmpty());
        QVERIFY(parseMessage("{\"test\":\"\xff\"}").isEmpty());
        QVERIFY(parseMessage(QByteArray(4096, ' ') + "{\"k\":1}").isEmpty());
        QCOMPARE(parseMessage("{\"k\":\"\\\":1\"}").size(), 1);
    }

    void rejectConfig()
    {
        auto reject = [&](const QString& key, const QJsonValue& value) {
            auto modified = config;
            modified[key] = value;
            QVERIFY2(!validConfig(modified), qPrintable(key));
        };
        reject("http_port", 5);
        reject("http_port", 65515);
        reject("version", "1");
        reject("client_private_key", "");
        reject("client_private_key", QString(64, 'a'));
        reject("host_public_key", "01" + QString(62, '0'));
        reject("host_virtual_ipv4", "10.30.40.2");
        reject("client_virtual_ipv4", "10.30.40.1");
        reject("client_virtual_ipv4", "10.30.40.255");
        reject("client_virtual_ipv4", "10.30.42.2");
        reject("client_virtual_ipv4", "10.30.40.02");
        reject("network_name", "line\nbreak");
        reject("extra", 1);
        reject("discovery_peers", QJsonArray{});
        reject("discovery_peers", QJsonArray{ "tcp://a:1", "tcp://A:1" });
        reject("discovery_peers", QJsonArray{ "udp://a:1", "udp://b:1", "udp://c:1", "udp://d:1" });
        for (const auto* uri : { "https://a:1", "tcp://a:0", "tcp://a:65536", "udp://a:1/",
                                 "udp://user@a:1", "udp://a:1#f", "udp://a:1?q" })
            reject("discovery_peers", QJsonArray{ uri });
    }

    void androidEnrollmentVector()
    {
        // Same public RFC 7748 keys and challenge as LanEnrollmentProofTest.
        QJsonObject fields{ { "version", 1 },
                            { "peer_list_version", 1 },
                            { "challenge",
                              "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f" },
                            { "host_ephemeral_public_key", config.value("client_public_key") } };
        const auto secret =
            QByteArray::fromHex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
        const auto request = enrollmentProof(fields, secret);
        QCOMPARE(request.size(), 4);
        QCOMPARE(request.value("client_public_key"), config.value("host_public_key"));
        QCOMPARE(
            request.value("proof").toString(),
            QStringLiteral("5b61f813288e29a4e097b71534bf18843c283a9194607bd41cf863dd06b8e823"));
        QVERIFY(enrollmentProof(fields, {}).isEmpty());
        fields.remove("peer_list_version");
        QVERIFY(enrollmentProof(fields, secret).isEmpty());
    }

    void grantBinding()
    {
        Invitation invitation{ "id", 1000, config };
        QVERIFY(!matchesInvitation(config, invitation));
        invitation.config["client_public_key"] = "temporary";
        QVERIFY(matchesInvitation(config, invitation));
        for (const char* key :
             { "host_virtual_ipv4", "host_public_key", "network_name", "http_port" }) {
            auto changed = config;
            changed.remove(key);
            QVERIFY(!matchesInvitation(changed, invitation));
        }
    }

    void exactRevocation()
    {
        auto body = parseMessage("{\"error\":\"enrollment_revoked\"}");
        QVERIFY(revoked(410, body));
        QVERIFY(!revoked(403, body));
        QVERIFY(!revoked(410, {}));
        body["detail"] = 1;
        QVERIFY(!revoked(410, body));
    }
};
QTEST_GUILESS_MAIN(InvitationTest)
#include "main.moc"
