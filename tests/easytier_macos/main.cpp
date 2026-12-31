#include "easytier.h"
#include <QJsonArray>
#include <QNetworkInterface>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QtTest>
#ifdef Q_OS_WIN
#include <winsock2.h>
#include <iphlpapi.h>
#include <QtEndian>
#endif

// RFC 7748 test keys. All peers and listeners in this test stay on this machine.
QJsonObject EasyTier::readRecord(const Host&)
{
    const int requested = qEnvironmentVariableIntValue("MOONLIGHT_TEST_HOST_PORT");
    const int hostPort = requested >= 6 && requested <= 65514 ? requested : 59889;
    return { { "secret", "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a" },
             { "public", "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a" },
             { "config",
               QJsonObject{ { "network_name", "moonlight-qt-test" },
                            { "http_port", hostPort },
                            { "host_virtual_ipv4", "10.149.0.1" },
                            { "client_virtual_ipv4", "10.149.0.2" },
                            { "host_public_key",
                              "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f" },
                            { "discovery_peer", "udp://127.0.0.1:59888" } } } };
}

class RouteTest : public QObject
{
    Q_OBJECT
private slots:
    void invitationPorts_data()
    {
        QTest::addColumn<QString>("subnet");
        QTest::newRow("default") << QString();
        // Exercise a real matching /24 without creating an adapter or contacting
        // the host. The test discovery peer is always on loopback.
        for (const auto& iface : QNetworkInterface::allInterfaces()) {
            if (!iface.flags().testFlag(QNetworkInterface::IsUp) ||
                iface.flags().testFlag(QNetworkInterface::IsLoopBack))
                continue;
            for (const auto& entry : iface.addressEntries()) {
                const auto ip = entry.ip();
                if (ip.protocol() == QAbstractSocket::IPv4Protocol && entry.prefixLength() == 24 &&
                    ip.isInSubnet(QHostAddress("100.64.0.0"), 10)) {
                    QTest::newRow("overlapping-overlay") << ip.toString().section('.', 0, 2);
                    return;
                }
            }
        }
    }

    void invitationPorts()
    {
        QFETCH(QString, subnet);
        const EasyTier::Host host{ "fixture", QSslCertificate() };
        const auto record = EasyTier::readRecord(host);
        auto config = record.value("config").toObject();
        if (!subnet.isEmpty()) {
            config.insert("host_virtual_ipv4", subnet + ".1");
            config.insert("client_virtual_ipv4", subnet + ".2");
        }
        config.insert("version", 1);
        config.insert("client_private_key", record.value("secret"));
        config.insert("client_public_key", record.value("public"));
        config.insert("discovery_peers", QJsonArray{ config.take("discovery_peer") });
        EasyTier::Invitation invite{ host.uuid, QDateTime::currentSecsSinceEpoch() + 60, config };
        bool occupied = false;
        auto route = EasyTier::startInvitation(invite, occupied);
        QVERIFY(route);
        QVERIFY(!occupied);
        QVERIFY(!EasyTier::current(host));
        QVERIFY(!EasyTier::startInvitation(invite, occupied));
        QVERIFY(occupied);

        const auto address = QHostAddress(route->endpoint.address());
        const auto base = route->endpoint.port();
        QCOMPARE(route->remoteHttpPort, config.value("http_port").toInt());
        QCOMPARE(route->remoteHttpsPort(), route->remoteHttpPort - 5);
        QVERIFY(qAbs(int(base) - route->remoteHttpPort) > 26);
        QCOMPARE(route->localHttpsPort(), base - 5);
        auto tcpOpen = [&](int offset) {
            QTcpSocket socket;
            socket.connectToHost(address, base + offset);
            return socket.waitForConnected(100);
        };
        QTRY_VERIFY_WITH_TIMEOUT(tcpOpen(0) && tcpOpen(-5), 5000);
        QVERIFY(!tcpOpen(7));
        QVERIFY(!tcpOpen(21));
        for (int offset = 9; offset <= 12; ++offset) {
            QUdpSocket socket;
            QVERIFY(socket.bind(address, base + offset, QAbstractSocket::DontShareAddress));
        }
        route.reset();
        QTRY_VERIFY_WITH_TIMEOUT(!tcpOpen(0) && !tcpOpen(-5), 5000);
    }

    void lifecycle()
    {
        const EasyTier::Host host{ "fixture", QSslCertificate() };
        auto lease = EasyTier::acquire(host);
        QVERIFY(lease);
        const QHostAddress address(lease->endpoint.address());
        QVERIFY(address.isLoopback());
        const int base = lease->endpoint.port();
        const int remote = lease->remoteHttpPort;
        for (const QString& scheme : { QStringLiteral("rtsp"), QStringLiteral("rtspenc") }) {
            const auto url = scheme + "://10.149.0.1:" + QString::number(remote + 21);
            QCOMPARE(lease->localRtspUrl(url),
                     scheme + "://" + address.toString() + ":" + QString::number(base + 21));
        }
        QVERIFY(lease->localRtspUrl({}).isEmpty());
        QVERIFY(lease->localRtspUrl("rtspenc://10.149.0.1:1").isEmpty());
        QVERIFY(qAbs(base - lease->remoteHttpPort) > 26);
        QCOMPARE(lease->remoteUsbPort, lease->remoteHttpPort + 7);
        QCOMPARE(lease->localUsbPort(), base + 7);
        auto second = EasyTier::current(host);
        QCOMPARE(second.get(), lease.get());
        QCOMPARE(EasyTier::acquire(host).get(), lease.get());
        bool portsInUse = false;
        auto other = EasyTier::acquire({ "another host", QSslCertificate() }, &portsInUse);
#ifdef Q_OS_MACOS
        QVERIFY(!other);
        QVERIFY(portsInUse);
#else
        QVERIFY(other);
        QVERIFY(!portsInUse);
        QCOMPARE(other->remoteHttpPort, lease->remoteHttpPort);
        QVERIFY(qAbs(int(other->endpoint.port()) - base) > 26);
#endif

        auto tcpOpen = [&](int offset) {
            QTcpSocket socket;
            socket.connectToHost(address, base + offset);
            return socket.waitForConnected(100);
        };
        QTRY_VERIFY_WITH_TIMEOUT(tcpOpen(0) && tcpOpen(-5) && tcpOpen(7) && tcpOpen(21), 5000);
        auto udpAvailable = [&](int offset) {
            QUdpSocket udp;
            return udp.bind(address, remote + offset, QAbstractSocket::DontShareAddress);
        };
        for (int offset : { 9, 10, 11, 12 }) {
#ifdef Q_OS_WIN
            // Binding to check readiness can take the socket just as the core
            // starts its UDP forwards. Inspect the IPv4 listener table instead.
            auto listening = [&] {
                ULONG size = 0;
                if (GetUdpTable(nullptr, &size, FALSE) != ERROR_INSUFFICIENT_BUFFER)
                    return false;
                QByteArray buffer(int(size), Qt::Uninitialized);
                auto table = reinterpret_cast<PMIB_UDPTABLE>(buffer.data());
                if (GetUdpTable(table, &size, FALSE) != NO_ERROR)
                    return false;
                for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                    const auto& row = table->table[i];
                    if (qFromBigEndian(quint32(row.dwLocalAddr)) == address.toIPv4Address() &&
                        qFromBigEndian(quint16(row.dwLocalPort)) == remote + offset)
                        return true;
                }
                return false;
            };
            QTRY_VERIFY_WITH_TIMEOUT(listening(), 5000);
#else
            QTRY_VERIFY_WITH_TIMEOUT(!udpAvailable(offset), 5000);
#endif
        }
        second.reset();
        QVERIFY(tcpOpen(0));
        lease.reset();
        QVERIFY(!EasyTier::current(host));
        for (int offset : { 9, 10, 11, 12 })
            QTRY_VERIFY_WITH_TIMEOUT(udpAvailable(offset), 5000);
        if (other)
            QVERIFY(other->running());
        QUdpSocket occupied;
        QVERIFY(occupied.bind(address, remote + 9, QAbstractSocket::DontShareAddress));
        QVERIFY(!EasyTier::acquire(host, &portsInUse));
        QVERIFY(portsInUse);
    }

    void hostPortsRemainAvailable()
    {
        const EasyTier::Host host{ "port separation", QSslCertificate() };
        const int base =
            EasyTier::readRecord(host).value("config").toObject().value("http_port").toInt();
        QTcpServer blocker;
        // With an explicit host port, leave the real Sunshine listener alone.
        if (!qEnvironmentVariableIsSet("MOONLIGHT_TEST_HOST_PORT"))
            QVERIFY(blocker.listen(QHostAddress::LocalHost, base - 5));
        auto route = EasyTier::acquire(host);
        QVERIFY(route);
        auto tcpOpen = [&] {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress(route->endpoint.address()), route->localHttpsPort());
            return socket.waitForConnected(100);
        };
        QTRY_VERIFY_WITH_TIMEOUT(tcpOpen(), 5000);
        QVERIFY(route->localHttpsPort() != base - 5);
        QVERIFY(route->running());
    }
};
QTEST_GUILESS_MAIN(RouteTest)
#include "main.moc"
