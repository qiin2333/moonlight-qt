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
        if (!message.isResponse() || m_Window.isActive())
            return;
        const auto records = message.records();
        for (const auto& record : records) {
            schedule(record);
            if (m_Window.isActive())
                break;
        }
    }

signals:
    void queryRequested(const QMdnsEngine::Message& message);
    void addressesChanged(quint16 port, const QVector<QHostAddress>& addresses);

private:
    void schedule(const QMdnsEngine::Record& record)
    {
        // Read the complete snapshot after the browser has processed cache
        // flushes and siblings. Repeated packets never extend the deadline.
        if (!m_Window.isActive() && record.name() == m_Hostname &&
            (record.type() == QMdnsEngine::A || record.type() == QMdnsEngine::AAAA))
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
        if (seen.isEmpty()) {
            // Losing all records isn't proof of replacement. Keep listening
            // even after the bounded initial query retries have run out.
            m_LastAddresses.clear();
            if (m_Retries > 0) {
                --m_Retries;
                start();
            }
            return;
        }
        if (seen == m_LastAddresses)
            return;
        m_LastAddresses = seen;
        m_Retries = 10;
        emit addressesChanged(m_Port, addresses);
    }

    const QByteArray m_Hostname;
    const quint16 m_Port;
    QMdnsEngine::Cache* const m_Cache;
    QTimer m_Window;
    QSet<QHostAddress> m_LastAddresses;
    int m_Retries = 10;
};
