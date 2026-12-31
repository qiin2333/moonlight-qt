#pragma once

#include <QSet>
#include <QTimer>
#include <QVector>
#include <utility>
#include <qmdnsengine/cache.h>
#include <qmdnsengine/dns.h>
#include <qmdnsengine/message.h>
#include <qmdnsengine/query.h>
#include <qmdnsengine/record.h>
#include <qmdnsengine/service.h>

// The browser updates its cache for A/AAAA answers without emitting
// serviceUpdated. Watch the cache for the lifetime of the SRV service.
class MdnsServiceWatcher final : public QObject
{
    Q_OBJECT
public:
    static constexpr int ResolutionWindowMs = 2000;

    MdnsServiceWatcher(const QMdnsEngine::Service& service, QMdnsEngine::Cache* cache,
                       QObject* parent, int windowMs = ResolutionWindowMs)
        : QObject(parent), m_Hostname(service.hostname()), m_Port(service.port()), m_Cache(cache)
    {
        m_Window.setSingleShot(true);
        m_Window.setInterval(windowMs);
        connect(&m_Window, &QTimer::timeout, this, &MdnsServiceWatcher::publish);
        connect(cache, &QMdnsEngine::Cache::recordExpired, this, &MdnsServiceWatcher::schedule);
    }

    bool matches(const QMdnsEngine::Service& service) const
    {
        return service.hostname() == m_Hostname && service.port() == m_Port;
    }

    void start()
    {
        QMdnsEngine::Message message;
        QMdnsEngine::Query query;
        query.setName(m_Hostname);
        query.setType(QMdnsEngine::A);
        message.addQuery(query);
        query.setType(QMdnsEngine::AAAA);
        message.addQuery(query);
        m_Window.start();
        emit queryRequested(message);
    }

    void observe(const QMdnsEngine::Message& message)
    {
        if (!message.isResponse())
            return;
        const auto records = message.records();
        for (const auto& record : records) {
            if (!matchesAddress(record))
                continue;
            schedule(record);
            const auto address = record.address();
            if (!record.ttl())
                m_Observed.removeAll(address);
            else if (!address.isNull() && !m_Observed.contains(address) && m_Observed.size() < 8)
                m_Observed.append(address);
        }
    }

signals:
    void queryRequested(const QMdnsEngine::Message& message);
    void addressesChanged(QObject* batch, quint16 port, const QVector<QHostAddress>& snapshot,
                          const QVector<QHostAddress>& candidates);

private:
    bool matchesAddress(const QMdnsEngine::Record& record) const
    {
        return record.name() == m_Hostname &&
               (record.type() == QMdnsEngine::A || record.type() == QMdnsEngine::AAAA);
    }

    void schedule(const QMdnsEngine::Record& record)
    {
        // Read the complete snapshot after the browser has processed cache
        // flushes and siblings. Repeated packets never extend the deadline.
        if (!m_Window.isActive() && matchesAddress(record))
            m_Window.start();
    }

    void publish()
    {
        QList<QMdnsEngine::Record> records;
        m_Cache->lookupRecords(m_Hostname, QMdnsEngine::A, records);
        m_Cache->lookupRecords(m_Hostname, QMdnsEngine::AAAA, records);
        QSet<QHostAddress> seen;
        QVector<QHostAddress> addresses;
        for (const auto& record : std::as_const(records)) {
            const auto address = record.address();
            if (!address.isNull() && !seen.contains(address)) {
                seen.insert(address);
                addresses.append(address);
            }
        }
        // A second cache-flush packet can remove a usable sibling. Verify
        // both, but only the final snapshot protects routes from rechecks.
        auto candidates = addresses;
        for (const auto& address : std::as_const(m_Observed)) {
            if (!seen.contains(address))
                candidates.append(address);
        }
        m_Observed.clear();
        const QSet<QHostAddress> all(candidates.cbegin(), candidates.cend());
        if (!seen.isEmpty() && seen == m_LastAddresses && all == m_LastCandidates)
            return;
        // Queued failures and retry timers belong to exactly one batch.
        delete m_Batch;
        m_Batch = nullptr;
        m_LastCandidates = all;
        m_LastAddresses = seen;
        if (seen.isEmpty()) {
            // Losing all records isn't proof of replacement. Keep listening
            // even after the bounded initial query retries have run out.
            if (m_Retries > 0) {
                --m_Retries;
                start();
            }
            return;
        }
        m_Retries = 10;
        m_Batch = new QObject(this);
        emit addressesChanged(m_Batch, m_Port, addresses, candidates);
    }

    const QByteArray m_Hostname;
    const quint16 m_Port;
    QMdnsEngine::Cache* const m_Cache;
    QTimer m_Window;
    QSet<QHostAddress> m_LastAddresses;
    QSet<QHostAddress> m_LastCandidates;
    QVector<QHostAddress> m_Observed;
    QObject* m_Batch = nullptr;
    int m_Retries = 10;
};
