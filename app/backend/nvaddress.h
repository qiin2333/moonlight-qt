#pragma once

#include <QHostAddress>
#include <QVector>

class QSettings;

#define DEFAULT_HTTP_PORT 47989
#define DEFAULT_HTTPS_PORT 47984

class NvAddress
{
public:
    NvAddress();
    explicit NvAddress(QString addr, uint16_t port);
    explicit NvAddress(QHostAddress addr, uint16_t port);

    uint16_t port() const;
    void setPort(uint16_t port);

    QString address() const;
    void setAddress(QString addr);
    void setAddress(QHostAddress addr);

    bool isNull() const;
    QString toString() const;
    static NvAddress parse(const QString& input);
    bool matchesHostInput(const QString& input) const;

    bool operator==(const NvAddress& other) const
    {
        return m_Address == other.m_Address &&
                m_Port == other.m_Port;
    }

    bool operator!=(const NvAddress& other) const
    {
        return !operator==(other);
    }

private:
    QString m_Address;
    uint16_t m_Port;
};

// Per-host user settings. Discovery and polling never replace this list.
struct HostAddresses
{
    static constexpr int MaxDiscovered = 8;
    QVector<QPair<NvAddress, QString>> manual;
    NvAddress preferred;
    QVector<NvAddress> discovered;
    bool remember(const NvAddress& endpoint, const QVector<NvAddress>& failedProbes = {});

    int indexOf(const NvAddress& address) const;
    bool add(const NvAddress& address, const QString& label = {});
    QVector<NvAddress> candidates(const NvAddress& active, const NvAddress& local,
                                  const NvAddress& remote, const NvAddress& ipv6,
                                  bool prioritizeLan) const;
    void load(QSettings& settings);
    void save(QSettings& settings) const;

    bool operator==(const HostAddresses& other) const
    {
        return manual == other.manual && preferred == other.preferred &&
               discovered == other.discovered;
    }
};

// TCP timings only determine probe order. The caller must verify serverinfo
// (including the paired certificate when available) before using any endpoint.
namespace HostRoute {
// One resolution can advertise several interfaces. Only a verified response
// adds a route; the other addresses merely protect siblings from eviction.
struct Discovery
{
    quint64 sequence = 0;
    QVector<NvAddress> endpoints;
    NvAddress advertisedIpv6;
    // Only these previously discovered routes were checked and failed by this task.
    QVector<NvAddress> failedProbes;
    // Host verification counter captured with the route list before network I/O.
    quint64 probeSnapshot = 0;
};

struct Sample
{
    NvAddress endpoint;
    int milliseconds = -1;
    bool onLink = false;
};
QVector<NvAddress> order(QVector<Sample> samples, const NvAddress& preferred,
                         const NvAddress& active);
QVector<NvAddress> measure(const QVector<NvAddress>& candidates, const NvAddress& preferred,
                           const NvAddress& active);
bool onLink(const NvAddress& endpoint);
QByteArray networkSignature();
QVector<NvAddress> discoveryCandidates(const QVector<QHostAddress>& addresses, quint16 port);
QVector<NvAddress> expand(const QHostAddress& address, quint16 port);
}
