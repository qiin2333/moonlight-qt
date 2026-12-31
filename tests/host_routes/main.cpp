#include "backend/nvcomputer.h"
#include <QCoreApplication>
#include <QTemporaryDir>

bool testMdnsWatcher();

static bool fullDiscoveryList()
{
    HostAddresses routes;
    for (int i = 1; i <= 8; ++i)
        routes.remember(NvAddress::parse(QStringLiteral("192.0.2.%1").arg(i)));
    const auto before = routes.discovered;
    const auto next = NvAddress::parse("192.0.2.9");
    if (before.size() != 8 || routes.remember(next) || routes.discovered != before)
        return false;
    return routes.remember(next, { before.last() }) && routes.discovered.size() == 8 &&
           routes.discovered.first() == before.first() && routes.discovered.last() == next &&
           !routes.discovered.contains(before.last());
}

static bool fullMixedDiscovery(const QString& file, bool replaceIpv6)
{
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue("uuid", "mixed-test");
    NvComputer host(settings), reply(settings);
    for (int i = 1; i <= HostAddresses::MaxDiscovered; ++i) {
        const auto ip = replaceIpv6 ? QStringLiteral("2001:db8::%1").arg(i)
                                    : QStringLiteral("192.0.2.%1").arg(i);
        host.routes.remember(NvAddress(QHostAddress(ip), DEFAULT_HTTP_PORT));
    }
    const auto stale = host.routes.discovered.last();
    auto& hint = replaceIpv6 ? host.ipv6Address : host.localAddress;
    hint = stale;
    const auto next = NvAddress::parse(replaceIpv6 ? "192.0.2.42" : "[2001:db8::42]:47989");
    // Batch 2 failed to reach this route, but batch 3 verified it before
    // batch 2 could merge. Reverification advances the sequence even when
    // the stored address list does not change.
    const auto before = host.routes.discovered;
    reply.activeAddress = stale;
    if (host.mergeEndpoint(reply, true, { 3, { stale }, {}, {} }) !=
        NvComputer::MergeResult::Unchanged)
        return false;
    reply.activeAddress = next;
    if (host.mergeEndpoint(reply, true, { 2, { next }, {}, { stale } }) !=
            NvComputer::MergeResult::Unchanged ||
        host.routes.discovered != before || hint != stale)
        return false;
    // A fresh failure can still free a slot for the other family.
    if (host.mergeEndpoint(reply, true,
                           { 4, { next }, {}, { stale }, host.verificationRevisionLocked() }) !=
            NvComputer::MergeResult::Changed ||
        !hint.isNull() || host.uniqueAddresses().contains(stale))
        return false;
    host.serialize(settings, false);
    NvComputer restored(settings);
    return restored.routes.discovered.size() == HostAddresses::MaxDiscovered &&
           restored.routes.discovered.contains(next) && !restored.uniqueAddresses().contains(stale);
}

static bool sameBatchReverification(const QString& file)
{
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue("uuid", "same-batch");
    NvComputer host(settings), reply(settings);
    const auto first = NvAddress::parse("192.0.2.1");
    const auto oldPort = NvAddress::parse("192.0.2.1:48989");
    const auto second = NvAddress::parse("192.0.2.2");
    host.routes.remember(first);
    host.routes.remember(oldPort);
    // A cache flush left only the second address in the final snapshot.
    // Both tasks started before the first address was reverified.
    const HostRoute::Discovery pending{
        7, { second }, {}, { first, oldPort }, host.verificationRevisionLocked()
    };
    reply.activeAddress = first;
    if (host.mergeEndpoint(reply, true, { 7, { second }, {}, {} }) !=
        NvComputer::MergeResult::Unchanged)
        return false;
    reply.activeAddress = second;
    if (host.mergeEndpoint(reply, true, pending) != NvComputer::MergeResult::Changed)
        return false;
    host.serialize(settings, false);
    NvComputer restored(settings);
    if (restored.routes.discovered != QVector<NvAddress>{ first, second })
        return false;
    // A retry in the same batch can still retire a route if it took its
    // snapshot after the successful verification.
    const HostRoute::Discovery retry{
        7, { second }, {}, { first }, host.verificationRevisionLocked()
    };
    return host.mergeEndpoint(reply, true, retry) == NvComputer::MergeResult::Changed &&
           host.routes.discovered == QVector<NvAddress>{ second };
}

static bool overlappingDiscoveries(const QString& file)
{
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue("uuid", "overlap-test");
    NvComputer host(settings), reply(settings);
    const auto stale = NvAddress::parse("192.0.2.1");
    const auto first = NvAddress::parse("192.0.2.2");
    const auto second = NvAddress::parse("192.0.2.3");
    const auto untested = NvAddress::parse("192.0.2.4");
    host.routes.remember(stale);
    host.routes.remember(untested);
    // Both tasks saw the same list. Only B finished probing the stale route;
    // neither task probed the endpoint that A is about to publish.
    const HostRoute::Discovery a{ 1, { first }, {}, {} };
    const HostRoute::Discovery b{ 2, { second }, {}, { stale } };
    reply.activeAddress = first;
    if (host.mergeEndpoint(reply, true, a) != NvComputer::MergeResult::Changed)
        return false;
    reply.activeAddress = second;
    if (host.mergeEndpoint(reply, true, b) != NvComputer::MergeResult::Changed)
        return false;
    host.serialize(settings, false);
    NvComputer restored(settings);
    return restored.routes.discovered == QVector<NvAddress>{ untested, first, second };
}

static bool replacedDiscovery(const QString& file)
{
    using Result = NvComputer::MergeResult;
    const auto old = NvAddress::parse("192.0.2.10");
    const auto moved = NvAddress::parse("192.0.2.11");
    const auto current = NvAddress::parse("192.0.2.11:48989");
    const auto sibling = NvAddress::parse("192.0.2.12:48989");
    const auto ipv6 = NvAddress::parse("[2001:db8::1]:47989");
    const auto wan = NvAddress::parse("203.0.113.20:48989");
    const auto overlay = NvAddress::parse("100.64.1.1");
    {
        QSettings settings(file, QSettings::IniFormat);
        settings.setValue("uuid", "discovery-test");
        // Loading a legacy list must not itself remove multi-interface hosts.
        settings.setValue("discoveredEndpoints", QStringList{ old.toString(), ipv6.toString() });
        NvComputer host(settings), reply(settings);
        host.localAddress = old;
        host.remoteAddress = NvAddress::parse("203.0.113.10");
        if (host.routes.discovered.size() != 2)
            return false;
        reply.activeAddress = moved;
        reply.remoteAddress = wan;
        if (host.mergeEndpoint(reply, true, { 1, { moved }, {}, { old } }) != Result::Changed ||
            host.localAddress != moved || host.remoteAddress != wan ||
            host.uniqueAddresses().contains(old) || !host.uniqueAddresses().contains(ipv6))
            return false;
        const HostRoute::Discovery batch{
            3, { current, sibling }, {}, { moved }, host.verificationRevisionLocked()
        };
        reply.activeAddress = current;
        if (host.mergeEndpoint(reply, true, batch) != Result::Changed ||
            host.connectionOrder(false).contains(moved) || host.localAddress != current ||
            host.uniqueAddresses().contains(sibling))
            return false;
        // A slow previous reply must not restore the old port or WAN hint.
        reply.activeAddress = moved;
        reply.remoteAddress = NvAddress::parse("203.0.113.10");
        if (host.mergeEndpoint(reply, true, { 2, { moved }, {}, { current } }) !=
                Result::Unchanged ||
            host.remoteAddress != wan || host.routes.discovered.contains(moved))
            return false;
        reply.remoteAddress = {};
        reply.activeAddress = sibling;
        if (host.mergeEndpoint(reply, true, batch) != Result::Changed ||
            !host.routes.discovered.contains(current) || !host.routes.discovered.contains(sibling))
            return false;
        host.serialize(settings, false);
    }
    QSettings settings(file, QSettings::IniFormat);
    NvComputer restored(settings), reply(settings);
    const auto saved = restored.connectionOrder(false);
    if (saved.size() != 4 || !saved.contains(current) || !saved.contains(sibling) ||
        !saved.contains(ipv6) || !saved.contains(wan))
        return false;

    // A server-reported overlay LocalIP alone cannot replace physical mDNS.
    restored.localAddress = overlay;
    restored.activeAddress = current;
    restored.activeHttpsPort = 48984;
    restored.state = NvComputer::CS_ONLINE;
    restored.routes.add(sibling, "wired");
    restored.routes.preferred = ipv6;
    reply.activeAddress = NvAddress::parse("[2001:db8::2]:48989");
    reply.remoteAddress = reply.ipv6Address = {};
    if (restored.mergeEndpoint(reply, true, { 4, { reply.activeAddress }, {}, { ipv6 } }) !=
            Result::Changed ||
        !restored.routes.discovered.contains(current) ||
        !restored.uniqueAddresses().contains(ipv6) || restored.routes.discovered.contains(ipv6))
        return false;
    reply.activeAddress = moved;
    if (restored.mergeEndpoint(reply, true, { 5, { moved }, {}, { current, sibling } }) !=
            Result::Changed ||
        restored.activeAddress != current || restored.activeHttpsPort != 48984 ||
        !restored.uniqueAddresses().contains(current) || restored.localAddress != overlay)
        return false;
    restored.activeAddress = moved;
    restored.serialize(settings, false);
    NvComputer finalHost(settings);
    const auto endpoints = finalHost.uniqueAddresses();
    return !endpoints.contains(current) && endpoints.contains(moved) &&
           endpoints.contains(sibling) && finalHost.routes.manual.size() == 1 &&
           finalHost.routes.manual.first().second == "wired" &&
           finalHost.routes.preferred == ipv6 && endpoints.contains(ipv6) &&
           endpoints.contains(overlay);
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    if (!replacedDiscovery(dir.filePath("discovery.ini")))
        return 20;
    if (!overlappingDiscoveries(dir.filePath("overlap.ini")))
        return 21;
    if (!testMdnsWatcher())
        return 22;
    if (!fullDiscoveryList())
        return 23;
    if (!fullMixedDiscovery(dir.filePath("full6.ini"), true) ||
        !fullMixedDiscovery(dir.filePath("full4.ini"), false))
        return 24;
    if (!sameBatchReverification(dir.filePath("same-batch.ini")))
        return 25;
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
