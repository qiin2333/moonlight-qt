#include "nvaddress.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QTcpSocket>
#include <QTimer>
#include <algorithm>
#include <QHostAddress>
#include <QSettings>
#include <QUrl>

NvAddress::NvAddress()
{
    setAddress(nullptr);
    setPort(0);
}

NvAddress::NvAddress(QString addr, uint16_t port)
{
    setAddress(addr);
    setPort(port);
}

NvAddress::NvAddress(QHostAddress addr, uint16_t port)
{
    setAddress(addr);
    setPort(port);
}

uint16_t NvAddress::port() const
{
    return m_Port;
}

QString NvAddress::address() const
{
    return m_Address;
}

void NvAddress::setPort(uint16_t port)
{
    m_Port = port;
}

void NvAddress::setAddress(QString addr)
{
    m_Address = addr;
}

void NvAddress::setAddress(QHostAddress addr)
{
    m_Address = addr.toString();
}

bool NvAddress::isNull() const
{
    return m_Address.isEmpty();
}

QString NvAddress::toString() const
{
    if (m_Address.isEmpty()) {
        return "<NULL>";
    }

    if (QHostAddress(m_Address).protocol() == QAbstractSocket::IPv6Protocol) {
        return QString("[%1]:%2").arg(m_Address).arg(m_Port);
    }
    else {
        return QString("%1:%2").arg(m_Address).arg(m_Port);
    }
}

NvAddress NvAddress::parse(const QString& input)
{
    const QString value = input.trimmed();
    // A bare IPv6 literal has no port. Require [address]:port for a custom port.
    QHostAddress literal;
    if (literal.setAddress(value)) {
        return NvAddress(literal, DEFAULT_HTTP_PORT);
    }
    // NvAddress::toString() prints a literal IPv6 scope separator. A URL
    // authority requires that same separator to be escaped.
    QString authority = value;
    if (authority.startsWith('[')) {
        authority.replace('%', QStringLiteral("%25"));
    }
    const QUrl url(QStringLiteral("moonlight://") + authority, QUrl::StrictMode);
    const int port = url.port(DEFAULT_HTTP_PORT);
    if (!url.isValid() || url.host().isEmpty() || !url.path().isEmpty() || url.hasQuery() ||
        url.hasFragment() || value.contains('@') || value.endsWith(':') || port <= 0 ||
        port > 65535) {
        return {};
    }
    return NvAddress(url.host(), static_cast<uint16_t>(port));
}

bool NvAddress::matchesHostInput(const QString& input) const
{
    const QHostAddress stored(m_Address);
    if (stored.protocol() != QAbstractSocket::IPv6Protocol) {
        return m_Address.compare(input, Qt::CaseInsensitive) == 0 ||
               toString().compare(input, Qt::CaseInsensitive) == 0;
    }

    // Adding a host normalizes IPv6 zero compression. A bare literal matches
    // any port, while a bracketed endpoint must match its parsed port.
    QHostAddress requested;
    if (input.startsWith('[')) {
        const auto endpoint = parse(input);
        if (endpoint.port() != m_Port) {
            return false;
        }
        requested.setAddress(endpoint.address());
    } else {
        requested.setAddress(input);
    }
    return stored == requested && stored.scopeId() == requested.scopeId();
}

int HostAddresses::indexOf(const NvAddress& address) const
{
    for (int i = 0; i < manual.size(); ++i) {
        if (manual.at(i).first == address) {
            return i;
        }
    }
    return -1;
}

bool HostAddresses::add(const NvAddress& address, const QString& label)
{
    if (address.isNull() || !address.port() || indexOf(address) >= 0) {
        return false;
    }
    manual.append(qMakePair(address, label.trimmed()));
    return true;
}

QVector<NvAddress> HostAddresses::candidates(const NvAddress& active, const NvAddress& local,
                                             const NvAddress& remote, const NvAddress& ipv6,
                                             bool prioritizeLan) const
{
    QVector<NvAddress> result;
    auto append = [&result](const NvAddress& address) {
        if (!address.isNull() && !result.contains(address)) {
            result.append(address);
        }
    };
    append(preferred);
    if (prioritizeLan) {
        append(local);
    }
    append(active);
    append(local);
    append(remote);
    append(ipv6);
    for (const auto& address : discovered)
        append(address);
    for (const auto& entry : manual) {
        append(entry.first);
    }
    return result;
}

bool HostAddresses::remember(const NvAddress& endpoint, const QVector<NvAddress>& failedProbes)
{
    const QHostAddress ip(endpoint.address());
    if (ip.isNull() || !endpoint.port())
        return false;
    const auto previous = discovered;
    // An overlapping task may have added routes since the probe snapshot.
    // Absence from this announcement is never sufficient to evict them.
    for (const auto& old : failedProbes) {
        if (old == endpoint)
            continue;
        const QHostAddress other(old.address());
        if (ip.protocol() != other.protocol() || ip.scopeId() != other.scopeId())
            continue;
        // Manual aliases, preferred and active endpoints are independent
        // sources in candidates(). Withdraw only the old discovery source.
        discovered.removeOne(old);
    }
    // Only displace a failed route from another family/scope if we
    // still need room after pruning same-link replacements.
    if (!discovered.contains(endpoint) && discovered.size() >= MaxDiscovered) {
        for (const auto& old : failedProbes) {
            if (discovered.removeOne(old))
                break;
        }
    }
    if (!discovered.contains(endpoint) && discovered.size() < MaxDiscovered)
        discovered.append(endpoint);
    return previous != discovered;
}

void HostAddresses::load(QSettings& settings)
{
    discovered.clear();
    // Reloading a snapshot is not evidence that one interface replaced another.
    for (const auto& value : settings.value("discoveredEndpoints").toStringList()) {
        const auto endpoint = NvAddress::parse(value);
        if (!endpoint.isNull() && !discovered.contains(endpoint)) {
            if (discovered.size() >= MaxDiscovered)
                discovered.removeFirst();
            discovered.append(endpoint);
        }
    }
    manual.clear();
    const int count = settings.beginReadArray("manualaddresses");
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        add(NvAddress::parse(settings.value("endpoint").toString()),
            settings.value("label").toString());
    }
    settings.endArray();
    if (manual.isEmpty()) {
        const int port = settings.value("manualport", DEFAULT_HTTP_PORT).toInt();
        if (port > 0 && port <= 65535) {
            const NvAddress legacy(settings.value("manualaddress").toString(),
                                   static_cast<uint16_t>(port));
            if (!legacy.isNull()) {
                const auto normalized = NvAddress::parse(legacy.toString());
                add(normalized.isNull() ? legacy : normalized);
            }
        }
    }
    preferred = NvAddress::parse(settings.value("preferredaddress").toString());
}

void HostAddresses::save(QSettings& settings) const
{
    QStringList endpoints;
    for (const auto& address : discovered)
        endpoints.append(address.toString());
    settings.setValue("discoveredEndpoints", endpoints);
    // Older clients can still use the first manual address.
    const NvAddress first = manual.isEmpty() ? NvAddress() : manual.first().first;
    settings.setValue("manualaddress", first.address());
    settings.setValue("manualport", first.port());
    settings.setValue("preferredaddress", preferred.isNull() ? QString() : preferred.toString());
    settings.beginWriteArray("manualaddresses", manual.size());
    for (int i = 0; i < manual.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue("endpoint", manual.at(i).first.toString());
        settings.setValue("label", manual.at(i).second);
    }
    settings.endArray();
}

static bool physicalLan(const QNetworkInterface& nic)
{
#ifdef Q_OS_MACOS
    // Qt reports Apple's peer-to-peer and low-latency auxiliary links
    // as Wi-Fi too. Neither is the infrastructure LAN receiving the AAAA.
    if (nic.name().startsWith("awdl") || nic.name().startsWith("llw"))
        return false;
#endif
    return nic.flags().testFlag(QNetworkInterface::IsUp) &&
           (nic.type() == QNetworkInterface::Ethernet || nic.type() == QNetworkInterface::Wifi);
}

static bool isOnLink(const QHostAddress& ip, const QList<QNetworkInterface>& interfaces,
                     const QHostAddress& local = {})
{
    if (ip.isNull() || ip.isLoopback())
        return false;
    for (const auto& nic : interfaces) {
        if (!physicalLan(nic))
            continue;
        for (const auto& entry : nic.addressEntries()) {
            if ((!local.isNull() && local != entry.ip()) || entry.prefixLength() <= 0 ||
                entry.ip().protocol() != ip.protocol() ||
                (ip.protocol() == QAbstractSocket::IPv4Protocol && entry.prefixLength() > 30))
                continue;
            if (ip.protocol() == QAbstractSocket::IPv6Protocol && ip.isLinkLocal() &&
                entry.ip().scopeId() != ip.scopeId() &&
                QString::number(nic.index()) != ip.scopeId())
                continue;
            if (entry.ip() != ip && ip.isInSubnet(entry.ip(), entry.prefixLength()))
                return true;
        }
    }
    return false;
}

bool HostRoute::onLink(const NvAddress& endpoint)
{
    return isOnLink(QHostAddress(endpoint.address()), QNetworkInterface::allInterfaces());
}

QVector<NvAddress> HostRoute::expand(const QHostAddress& address, quint16 port)
{
    if (!port || address.isNull() || address.isLoopback() || address.isMulticast() ||
        address == QHostAddress::AnyIPv4 || address == QHostAddress::AnyIPv6)
        return {};
    if (address.protocol() != QAbstractSocket::IPv6Protocol || !address.isLinkLocal() ||
        !address.scopeId().isEmpty())
        return { NvAddress(address, port) };

    // AAAA records have no zone. Try only locally configured LAN links.
    QVector<NvAddress> result;
    for (const auto& nic : QNetworkInterface::allInterfaces()) {
        if (!physicalLan(nic))
            continue;
        for (const auto& entry : nic.addressEntries()) {
            if (entry.ip().protocol() == address.protocol() && entry.ip().isLinkLocal()) {
                auto scoped = address;
                scoped.setScopeId(nic.name());
                result.append(NvAddress(scoped, port));
                break;
            }
        }
    }
    return result;
}

QVector<NvAddress> HostRoute::discoveryCandidates(const QVector<QHostAddress>& addresses,
                                                  quint16 port)
{
    // Reserve a slot for each family regardless of DNS record order.
    QVector<NvAddress> result;
    for (const auto& ip : addresses) {
        for (const auto& endpoint : expand(ip, port)) {
            if (result.contains(endpoint))
                continue;
            if (result.size() < HostAddresses::MaxDiscovered)
                result.append(endpoint);
            else if (std::none_of(result.cbegin(), result.cend(), [&](const NvAddress& other) {
                         return QHostAddress(other.address()).protocol() == ip.protocol();
                     })) {
                result.last() = endpoint;
                return result;
            }
        }
    }
    return result;
}

QVector<NvAddress> HostRoute::order(QVector<Sample> samples, const NvAddress& preferred,
                                    const NvAddress& active)
{
    // Give a verified current path a jitter margin. Prefer an on-link route
    // at comparable latency, but don't force a slow LAN over a fast alternative.
    auto score = [&](const Sample& s) {
        if (s.endpoint == preferred)
            return -1;
        if (s.milliseconds < 0)
            return 100000;
        return s.milliseconds + (s.onLink ? 0 : 5) +
               (active.isNull() || s.endpoint == active ? 0 : 3 + s.milliseconds / 5);
    };
    std::stable_sort(samples.begin(), samples.end(), [&](const Sample& a, const Sample& b) {
        const int left = score(a), right = score(b);
        if (left == right)
            return a.onLink && !b.onLink;
        return left < right;
    });
    QVector<NvAddress> result;
    for (const auto& s : samples)
        result.append(s.endpoint);
    return result;
}

QVector<NvAddress> HostRoute::measure(const QVector<NvAddress>& candidates,
                                      const NvAddress& preferred, const NvAddress& active)
{
    if (candidates.size() < 2)
        return candidates;
    const auto interfaces = QNetworkInterface::allInterfaces();
    QVector<Sample> samples;
    QVector<QVector<int>> times(candidates.size());
    for (const auto& endpoint : candidates)
        samples.append(Sample{ endpoint });
    // Parallel connects bound the cost of stale WAN addresses. Never send
    // application data during measurement. Keep slow paths as fallbacks.
    for (int round = 0; round < 3; ++round) {
        int pending = 0;
        QElapsedTimer timer;
        QEventLoop loop;
        timer.start();
        for (int i = 0; i < candidates.size() && i < 16; ++i) {
            const auto endpoint = candidates.at(i);
            if (round && times[i].isEmpty())
                continue;
            auto socket = new QTcpSocket(&loop);
            socket->setProxy(QNetworkProxy::NoProxy);
            ++pending;
            const auto start = timer.elapsed();
            // Count each socket once, even if a connected peer immediately
            // closes the connection while other probes are pending.
            QObject::connect(socket, &QTcpSocket::stateChanged, &loop,
                             [&, socket, i, start](QAbstractSocket::SocketState state) {
                                 if (state != QAbstractSocket::ConnectedState &&
                                     state != QAbstractSocket::UnconnectedState)
                                     return;
                                 socket->disconnect(&loop);
                                 if (state == QAbstractSocket::ConnectedState) {
                                     times[i].append(int(timer.elapsed() - start));
                                     if (times[i].size() == 1)
                                         samples[i].onLink =
                                             isOnLink(socket->peerAddress(), interfaces,
                                                      socket->localAddress());
                                 }
                                 if (!--pending)
                                     loop.quit();
                             });
            socket->connectToHost(endpoint.address(), endpoint.port());
        }
        QTimer::singleShot(180, &loop, &QEventLoop::quit);
        if (pending)
            loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    for (int i = 0; i < samples.size(); ++i) {
        auto& t = times[i];
        std::sort(t.begin(), t.end());
        if (!t.isEmpty())
            samples[i].milliseconds = t[t.size() / 2] + (3 - t.size()) * 50;
        qInfo() << "Route probe" << samples[i].endpoint.toString() << "TCP ms" << t << "on-link"
                << samples[i].onLink;
    }
    return order(samples, preferred, active);
}
