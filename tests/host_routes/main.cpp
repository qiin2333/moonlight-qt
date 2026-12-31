#include "backend/nvcomputer.h"
#include <QCoreApplication>
#include <QTemporaryDir>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    QSettings settings(dir.filePath("host.ini"), QSettings::IniFormat);
    settings.setValue("uuid", "paired-host");
    NvComputer host(settings), discovery(settings);
    for (int i = 0; i < 3; ++i)
        host.recordDirectFailure(false);
    if (host.directFailures != 3 || host.directProbeFailures != 0)
        return 16;
    for (int i = 0; i < 3; ++i)
        host.recordDirectFailure(true);
    if (host.directFailures != 6 || host.directProbeFailures != 3)
        return 17;
    host.recordDirectFailure(false);
    if (host.directProbeFailures != 0)
        return 18;
    host.resetDirectFailures();
    if (host.directFailures || host.directProbeFailures)
        return 19;
    if (host.appListReady())
        return 13;
    host.appListRevision = host.pathRevision;
    if (!host.appListReady())
        return 14;
    ++host.pathRevision;
    if (host.appListReady())
        return 15;
    const auto lan = NvAddress::parse("[fe80::12%en7]:48888");
    const auto gateway = NvAddress::parse("192.0.2.20");
    host.routes.add(lan, "wired");
    host.routes.preferred = lan;
    host.activeAddress = lan;
    host.activeHttpsPort = 48883;
    host.state = NvComputer::CS_ONLINE;
    discovery.activeAddress = gateway;
    discovery.activeHttpsPort = 47984;
    using Result = NvComputer::MergeResult;
    if (host.mergeEndpoint(discovery, true) != Result::Changed ||
        host.mergeEndpoint(discovery, true) != Result::Unchanged || host.activeAddress != lan ||
        host.activeHttpsPort != 48883 || host.routes.preferred != lan ||
        host.routes.manual.size() != 1 || host.discoveryRevision != 1 || host.addressRevision ||
        host.connectionOrder(false) != QVector<NvAddress>{ lan, gateway })
        return 2;
    // IPv6 won the race, then IPv4 completed STUN. A later discovery
    // should also refresh the public endpoint even if the LAN IP is unchanged.
    for (const auto& ip : { "203.0.113.1", "203.0.113.2" }) {
        discovery.remoteAddress = NvAddress::parse(ip);
        if (host.mergeEndpoint(discovery, true) != Result::Changed ||
            host.remoteAddress != discovery.remoteAddress || host.activeAddress != lan ||
            host.activeHttpsPort != 48883 || host.routes.preferred != lan ||
            host.mergeEndpoint(discovery, true) != Result::Unchanged)
            return 8;
    }
    discovery.ipv6Address = NvAddress::parse("[2001:db8::123]:48123");
    if (host.mergeEndpoint(discovery, true) != Result::Changed ||
        host.routes.discovered.contains(discovery.ipv6Address) ||
        !host.connectionOrder(false).contains(discovery.ipv6Address) || host.activeAddress != lan ||
        host.activeHttpsPort != 48883)
        return 9;
    host.serialize(settings, false);
    NvComputer restored(settings);
    if (restored.ipv6Address != discovery.ipv6Address ||
        restored.routes.discovered.contains(discovery.ipv6Address))
        return 10;
    discovery.uuid = "different";
    if (host.mergeEndpoint(discovery, false) != Result::Rejected || host.update(discovery) ||
        host.activeAddress != lan)
        return 3;
    discovery.uuid = host.uuid;
    if (host.mergeEndpoint(discovery, false) != Result::Changed || host.activeAddress != lan ||
        host.addressRevision != 1)
        return 4;
    host.routes.preferred = {};
    host.localAddress = gateway;
    if (host.connectionOrder(false).first() != lan)
        return 5;
    QFile fixture(":/clipboard-test/server.pem");
    if (!fixture.open(QIODevice::ReadOnly))
        return 6;
    host.serverCert = QSslCertificate(fixture.readAll());
    if (host.serverCert.isNull() || host.mergeEndpoint(discovery, true) != Result::Rejected)
        return 7;
    host.directEnrolled = host.directRetryRequested = host.directConnecting = true;
    host.clearDirectEnrollmentLocked();
    if (host.activeAddress != lan || host.activeHttpsPort != 48883 ||
        host.state != NvComputer::CS_ONLINE || host.directEnrolled || host.directRetryRequested ||
        host.directConnecting)
        return 11;
    const NvAddress forwarded("127.0.0.1", 18432);
    host.activeAddress = host.easyTierAddress = forwarded;
    host.directEnrolled = host.directRetryWaiting = host.directPortsInUse = true;
    host.qualityAge.start();
    host.clearDirectEnrollmentLocked();
    if (host.state != NvComputer::CS_UNKNOWN || !host.activeAddress.isNull() ||
        host.activeHttpsPort || !host.easyTierAddress.isNull() || host.directRetryWaiting ||
        host.directPortsInUse || host.qualityAge.isValid() ||
        host.directEnrollmentGeneration != 2 || host.connectionOrder(false).contains(forwarded))
        return 12;
    qInfo() << "host_routes=passed";
}
