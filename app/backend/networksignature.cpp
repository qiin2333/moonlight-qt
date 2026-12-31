#include "nvaddress.h"
#include <QCryptographicHash>
#include <QNetworkInterface>

#ifdef Q_OS_WIN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#elif defined(Q_OS_MACOS)
#include <SystemConfiguration/SystemConfiguration.h>
#elif defined(Q_OS_LINUX)
#include <QFile>
#endif

namespace {
// DHCP may reuse the same address on a different network. Include next hops,
// but not volatile route counters, lifetimes or timestamps.
void appendDefaultRoutes(QStringList& entries)
{
#ifdef Q_OS_WIN
    PMIB_IPFORWARD_TABLE2 table = nullptr;
    if (GetIpForwardTable2(AF_UNSPEC, &table) != NO_ERROR)
        return;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& route = table->Table[i];
        if (route.DestinationPrefix.PrefixLength != 0)
            continue;
        const QHostAddress gateway(reinterpret_cast<const sockaddr*>(&route.NextHop));
        entries << QStringLiteral("route/%1/%2/%3")
                       .arg(route.InterfaceIndex)
                       .arg(gateway.toString())
                       .arg(route.Metric);
    }
    FreeMibTable(table);
#elif defined(Q_OS_MACOS)
    for (const auto key :
         { CFSTR("State:/Network/Global/IPv4"), CFSTR("State:/Network/Global/IPv6") }) {
        const auto value = SCDynamicStoreCopyValue(nullptr, key);
        if (!value)
            continue;
        if (CFGetTypeID(value) == CFDictionaryGetTypeID()) {
            const auto dict = static_cast<CFDictionaryRef>(value);
            for (const auto field : { CFSTR("PrimaryInterface"), CFSTR("Router") }) {
                const auto item = CFDictionaryGetValue(dict, field);
                if (item && CFGetTypeID(item) == CFStringGetTypeID())
                    entries << QString::fromCFString(key) + "/" + QString::fromCFString(field) +
                                   "/" + QString::fromCFString(static_cast<CFStringRef>(item));
            }
        }
        CFRelease(value);
    }
#elif defined(Q_OS_LINUX)
    for (bool ipv6 : { false, true }) {
        QFile file(ipv6 ? QStringLiteral("/proc/net/ipv6_route")
                        : QStringLiteral("/proc/net/route"));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        while (true) {
            const auto line = file.readLine();
            if (line.isEmpty())
                break;
            const auto fields = line.simplified().split(' ');
            if (ipv6 && fields.size() >= 10 && fields[0] == QByteArray(32, '0') &&
                fields[1] == "00")
                entries << QString::fromLatin1("v6/" + fields[9] + "/" + fields[4] + "/" +
                                               fields[5]);
            if (!ipv6 && fields.size() >= 8 && fields[1] == "00000000" && fields[7] == "00000000")
                entries << QString::fromLatin1("v4/" + fields[0] + "/" + fields[2] + "/" +
                                               fields[6]);
        }
    }
#else
    Q_UNUSED(entries)
#endif
}
}

QByteArray HostRoute::networkSignature()
{
    QStringList entries;
    for (const auto& nic : QNetworkInterface::allInterfaces()) {
        if (!nic.flags().testFlag(QNetworkInterface::IsUp) ||
            nic.flags().testFlag(QNetworkInterface::IsLoopBack))
            continue;
        for (const auto& entry : nic.addressEntries()) {
            if (!entry.ip().isLinkLocal())
                entries << nic.name() + "/" + entry.ip().toString() + "/" +
                               QString::number(entry.prefixLength());
        }
    }
    appendDefaultRoutes(entries);
    entries.sort();
    return QCryptographicHash::hash(entries.join('\n').toUtf8(), QCryptographicHash::Sha256);
}
