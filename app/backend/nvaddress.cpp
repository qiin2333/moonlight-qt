#include "nvaddress.h"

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
    for (const auto& entry : manual) {
        append(entry.first);
    }
    return result;
}

void HostAddresses::load(QSettings& settings)
{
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
