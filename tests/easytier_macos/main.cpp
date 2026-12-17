#include "easytier.h"
#include <QJsonArray>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QtTest>

// RFC 7748 test keys. All peers and listeners in this test stay on this machine.
QJsonObject EasyTier::readRecord(const Host&)
{
    return { { "secret", "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a" },
             { "public", "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a" },
             { "config",
               QJsonObject{ { "network_name", "moonlight-qt-test" },
                            { "http_port", 59889 },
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
    void lifecycle()
    {
        const EasyTier::Host host{ "fixture", QSslCertificate() };
        auto lease = EasyTier::acquire(host);
        QVERIFY(lease);
        QCOMPARE(lease->endpoint.address(), QStringLiteral("127.0.0.1"));
        auto second = EasyTier::current(host);
        QCOMPARE(second.get(), lease.get());
        QCOMPARE(EasyTier::acquire(host).get(), lease.get());
        bool portsInUse = false;
        QVERIFY(!EasyTier::acquire({ "another host", QSslCertificate() }, &portsInUse));
        QVERIFY(portsInUse);

        auto tcpOpen = [&] {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, lease->endpoint.port());
            return socket.waitForConnected(100);
        };
        QTRY_VERIFY_WITH_TIMEOUT(tcpOpen(), 5000);
        const quint16 port = lease->endpoint.port() + 9;
        auto udpAvailable = [port] {
            QUdpSocket udp;
            return udp.bind(QHostAddress::LocalHost, port, QAbstractSocket::DontShareAddress);
        };
        QTRY_VERIFY_WITH_TIMEOUT(!udpAvailable(), 5000);
        second.reset();
        QVERIFY(tcpOpen());
        lease.reset();
        QVERIFY(!EasyTier::current(host));
        QTRY_VERIFY_WITH_TIMEOUT(udpAvailable(), 5000);
    }

    void failedStartupCanRetry()
    {
        const EasyTier::Host host{ "startup failure", QSslCertificate() };
        QTcpServer blocker;
        QVERIFY(blocker.listen(QHostAddress::LocalHost, 59884));

        auto failedLease = EasyTier::acquire(host);
        QVERIFY(failedLease);
        QTRY_VERIFY_WITH_TIMEOUT(!EasyTier::current(host), 5000);

        blocker.close();
        bool portsInUse = false;
        auto retry = EasyTier::acquire(host, &portsInUse);
        QVERIFY(!portsInUse);
        QVERIFY(retry);
        QVERIFY(retry != failedLease);
        auto tcpOpen = [&] {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, retry->endpoint.port());
            return socket.waitForConnected(100);
        };
        QTRY_VERIFY_WITH_TIMEOUT(tcpOpen(), 5000);
    }
};
QTEST_GUILESS_MAIN(RouteTest)
#include "main.moc"
