#include "backend/mdnsservicewatcher.h"
#include "backend/nvaddress.h"
#include <QEventLoop>
#include <QPointer>

// Feed actual cache records through the address-only notification path. No
// service metadata changes between the initial and replacement announcements.
bool testMdnsWatcher()
{
    using namespace QMdnsEngine;
    Cache cache;
    Service service;
    service.setHostname("desktop.local.");
    service.setPort(47989);
    MdnsServiceWatcher watcher(service, &cache, nullptr, 20);
    QVector<QVector<QHostAddress>> batches;
    QVector<QHostAddress> checks;
    QPointer<QObject> current;
    QObject::connect(&watcher, &MdnsServiceWatcher::addressesChanged,
                     [&](QObject* batch, quint16 port, const QVector<QHostAddress>& addresses,
                         const QVector<QHostAddress>& candidates) {
                         current = batch;
                         checks = candidates;
                         if (port == service.port())
                             batches.append(addresses);
                     });
    auto announce = [&](const QHostAddress& ip, quint32 ttl = 120) {
        Record record;
        record.setName(service.hostname());
        record.setType(ip.protocol() == QAbstractSocket::IPv4Protocol ? A : AAAA);
        record.setAddress(ip);
        record.setFlushCache(true);
        record.setTtl(ttl);
        cache.invalidateRecord(record);
        cache.addRecord(record);
        Message message;
        message.setResponse(true);
        message.addRecord(record);
        watcher.observe(message);
    };
    auto waitForBatch = [] {
        QEventLoop loop;
        QTimer::singleShot(80, Qt::PreciseTimer, &loop, &QEventLoop::quit);
        loop.exec();
    };
    const QHostAddress old("192.0.2.10"), moved("192.0.2.11");
    const QHostAddress flushed("192.0.2.9");
    const QHostAddress old6("2001:db8::1"), moved6("2001:db8::2");
    watcher.start();
    announce(flushed);
    announce(old);
    announce(old6);
    waitForBatch();
    if (batches.size() != 1 || batches.last() != QVector<QHostAddress>{ old, old6 } ||
        checks.size() != 3 || !checks.contains(flushed) || !checks.contains(old) || !current)
        return false;
    const auto snapshot = HostRoute::discoveryCandidates(batches.last(), service.port());
    HostAddresses routes;
    const NvAddress stale(flushed, service.port());
    routes.remember(stale);
    if (snapshot.contains(stale) || !routes.remember(NvAddress(old, service.port()), { stale }) ||
        routes.discovered.contains(stale))
        return false;
    const auto first = current;
    announce(moved);
    waitForBatch();
    if (first || batches.size() != 2 || batches.last() != QVector<QHostAddress>{ moved, old6 })
        return false;
    announce(moved6);
    waitForBatch();
    if (batches.size() != 3 || batches.last() != QVector<QHostAddress>{ moved, moved6 })
        return false;
    const auto active = current;
    int retries = 0;
    QTimer::singleShot(40, active.data(), [&] { ++retries; });
    announce(moved6);
    announce(moved);
    waitForBatch();
    if (batches.size() != 3 || active != current || retries != 1)
        return false;
    QTimer::singleShot(40, active.data(), [&] { ++retries; });
    announce(moved, 0);
    announce(moved6, 0);
    waitForBatch();
    if (batches.size() != 3 || active || retries != 1)
        return false;
    announce(moved);
    waitForBatch();
    return batches.size() == 4 && batches.last() == QVector<QHostAddress>{ moved };
}
