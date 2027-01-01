#include "computermanager.h"
#include "streamlock.h"
#include "mdnsservicewatcher.h"
#include "boxartmanager.h"
#ifdef HAVE_EASYTIER
#include "easytier.h"
#include "remoteinvitation.h"
#include <QDateTime>
#endif
#include "nvcomputer.h"
#include "nvhttp.h"
#include "nvpairingmanager.h"
#include "streamqualityprobe.h"
#include "reconnectbudget.h"

#include <Limelight.h>
#include <QtEndian>

#include <QThread>
#include <QThreadPool>
#include <QCoreApplication>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QElapsedTimer>
#include <QUuid>
#include <algorithm>
#include <memory>
#ifdef HAVE_EASYTIER
#include <future>
#include <vector>
#endif

#define SER_HOSTS "hosts"
#define SER_HOSTS_BACKUP "hostsbackup"

class PcMonitorThread : public QThread
{
    Q_OBJECT

#define TRIES_BEFORE_OFFLINING 2
#define POLLS_PER_APPLIST_FETCH 10

#ifdef HAVE_EASYTIER
    static constexpr int DIRECT_ATTEMPT_MS = 20000;
    static constexpr int DIRECT_ATTEMPT_PATIENT_MS = 65000;
    static constexpr int DIRECT_RETRY_DELAYS_MS[] = { 5000, 20000, 60000 };
    static constexpr int RECOVERY_DELAYS_MS[] = { 1000, 3000, 8000 };
    quint64 m_EnrollmentGeneration = 0;
#endif

public:
    PcMonitorThread(NvComputer* computer)
        : m_Computer(computer)
    {
        setObjectName("Polling thread for " + computer->name);
    }

private:
    bool tryPollComputer(QNetworkAccessManager* nam, NvAddress address, bool& changed,
                         bool direct = false, const ReconnectBudget* budget = nullptr)
    {
        auto response = m_Computer->queryEndpoint(nam, address, direct, budget);
        if (!response)
            return false;
        return publish(*response, direct, changed);
    }

    bool publish(const NvComputer& newState, bool direct, bool& changed)
    {
        const auto& address = newState.activeAddress;
        QWriteLocker lock(&m_Computer->lock);
        // A user may have removed this endpoint while serverinfo was in flight.
        if (isInterruptionRequested() || m_Revision != m_Computer->addressRevision ||
            m_Computer->serverCert != newState.serverCert ||
            (!direct && !m_Computer->addressesLocked().contains(address))) {
            return false;
        }
#ifdef HAVE_EASYTIER
        if (direct && m_EnrollmentGeneration != m_Computer->directEnrollmentGeneration)
            return false;
#endif
        // Publish the route marker and active endpoint under the same host lock.
        if (m_Computer->activeAddress != address || m_Computer->state != NvComputer::CS_ONLINE)
            qInfo() << "Verified route" << address.toString() << "HTTPS" << newState.activeHttpsPort
                    << (direct                                    ? "EasyTier"
                        : address == m_Computer->routes.preferred ? "preferred"
                        : m_Computer->routes.preferred.isNull()   ? "automatic"
                                                                  : "fallback");
        changed |= m_Computer->updateLocked(newState, true);
        return true;
    }

#ifdef HAVE_EASYTIER
    // A verified remote fallback shouldn't wait behind several stale LAN IPs.
    // All candidates share the same deadline and must prove the paired identity.
    bool tryNearbyHost(bool& changed)
    try {
        ReconnectBudget budget(600);
        std::vector<std::future<std::unique_ptr<NvComputer>>> requests;
        int v4 = 4, v6 = 1;
        for (const auto& address : m_Computer->connectionOrder(false)) {
            if (budget.stopped() || isInterruptionRequested())
                break;
            if (!HostRoute::onLink(address))
                continue;
            int& slotsLeft =
                QHostAddress(address.address()).protocol() == QAbstractSocket::IPv6Protocol ? v6
                                                                                            : v4;
            if (slotsLeft-- <= 0)
                continue;
            requests.push_back(std::async(std::launch::async, [this, address, &budget] {
                QNetworkAccessManager manager;
                auto result = m_Computer->queryEndpoint(&manager, address, false, &budget);
                if (!result || result->pairState != NvComputer::PS_PAIRED || budget.stopped())
                    return std::unique_ptr<NvComputer>();
                budget.cancel();
                return result;
            }));
        }
        for (auto& request : requests) {
            auto host = request.get();
            if (host)
                return publish(*host, false, changed);
        }
        return false;
    } catch (const std::system_error&) {
        // Thread creation can fail under load. Keep the verified remote route.
        return false;
    }
#endif

    bool updateAppList(QNetworkAccessManager* nam, bool& changed)
    {
        QReadLocker guard(&m_Computer->lock);
        if (m_Computer->state != NvComputer::CS_ONLINE || m_Computer->activeAddress.isNull() ||
            m_Computer->pairState != NvComputer::PS_PAIRED)
            return false;
        const auto revision = m_Computer->pathRevision;
        const auto generation = m_Computer->directEnrollmentGeneration;
        const auto endpoint = m_Computer->activeAddress;
        const auto cert = m_Computer->serverCert;
        const bool direct = endpoint == m_Computer->easyTierAddress;
        NvHTTP http(m_Computer, nam);
        guard.unlock();
        QElapsedTimer elapsed;
        elapsed.start();
        std::optional<QVector<NvApp>> appList;
        try {
            appList = http.getAppList();
        } catch (...) {
            // Preserve a usable cached list on transport or parsing failure.
        }

        QWriteLocker lock(&m_Computer->lock);
        if (isInterruptionRequested() || m_Revision != m_Computer->addressRevision ||
            revision != m_Computer->pathRevision ||
            generation != m_Computer->directEnrollmentGeneration ||
            endpoint != m_Computer->activeAddress || cert != m_Computer->serverCert ||
            m_Computer->pairState != NvComputer::PS_PAIRED)
            return false;
        m_Computer->directListFailed = !appList && !m_Computer->appListReady();
        if (!appList)
            return false;
        if (direct && !m_Computer->appListReady())
            qInfo() << "Initial remote app list loaded in" << elapsed.elapsed() << "ms";
        changed |= m_Computer->updateAppList(std::move(*appList));
        m_Computer->appListRevision = revision;
        return true;
    }

    void run() override
    {
        // Reduce the power and performance impact of our
        // computer status polling while it's running.
        setPriority(QThread::LowPriority);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
        setServiceLevel(QThread::QualityOfService::Eco);
#endif

        // Share the QNetworkAccessManager to conserve resources when polling.
        // Each instance creates a worker thread, so sharing them ensures that
        // we are not spamming a new thread for every single polling attempt.
        //
        // Since QThread inherit the priority of the current thread, this also
        // ensures that the NAM's worker thread will inherit our lower priority.
        QNetworkAccessManager nam;

#ifdef HAVE_EASYTIER
        std::shared_ptr<EasyTier::Route> route;
        QElapsedTimer attempt, retry, enrollment;
        NvAddress lastSyncAddress;
        bool forceEnrollmentRefresh = false;
        bool userRetry = false;
        bool patientAttempt = false;
        bool portsInUse = false;
        int recovery = 0;
#endif
        QByteArray lastNetwork;
        QElapsedTimer networkCheck;
#ifdef HAVE_EASYTIER
        auto clearDirectConnecting = qScopeGuard([this] {
            bool changed = false;
            {
                QWriteLocker lock(&m_Computer->lock);
                changed = m_Computer->directConnecting;
                m_Computer->directConnecting = false;
            }
            if (changed)
                emit computerStateChanged(m_Computer);
        });
#endif
        // Always fetch the applist the first time
        int pollsSinceLastAppListFetch = POLLS_PER_APPLIST_FETCH;
        QElapsedTimer measured;
        quint32 previousDiscovery = 0;
        while (!isInterruptionRequested()) {
            quint32 addressRevision, discovery;
            bool wasOnline;
            {
                QReadLocker lock(&m_Computer->lock);
                addressRevision = m_Computer->addressRevision;
                discovery = m_Computer->discoveryRevision;
                wasOnline = m_Computer->state == NvComputer::CS_ONLINE;
            }
            bool stateChanged = false;
            bool online = false;
            int pollDelayMs = 3000;
            bool recovering = false;
            bool skipOrdinary = false;
            bool limitOrdinary = false;
            bool checkNetwork = false;
            {
                QReadLocker lock(&m_Computer->lock);
                checkNetwork = m_Computer->qualityAge.isValid();
            }
#ifdef HAVE_EASYTIER
            checkNetwork |= bool(route) || retry.isValid();
#endif
            if (checkNetwork && (!networkCheck.isValid() || networkCheck.elapsed() >= 2000)) {
                const auto network = HostRoute::networkSignature();
                networkCheck.start();
#ifdef HAVE_EASYTIER
                if (!lastNetwork.isEmpty() && lastNetwork != network) {
                    route.reset();
                    retry.invalidate();
                    attempt.invalidate();
                    recovery = 0;
                    measured.invalidate();
                    lastSyncAddress = {};
                    nam.clearConnectionCache();
                    QWriteLocker lock(&m_Computer->lock);
                    ++m_Computer->pathRevision;
                    m_Computer->resetDirectFailures();
                    stateChanged = true;
                }
#endif
                lastNetwork = network;
                QWriteLocker lock(&m_Computer->lock);
                if (m_Computer->qualityAge.isValid() &&
                    (!m_Computer->qualityFresh() || m_Computer->qualityNetwork != network)) {
                    m_Computer->qualityAge.invalidate();
                    stateChanged = true;
                }
            }
            const bool recheck = !measured.isValid() || measured.elapsed() >= 30000 ||
                                 previousDiscovery != discovery || m_Revision != addressRevision;
            previousDiscovery = discovery;
            m_Revision = addressRevision;
#ifdef HAVE_EASYTIER
            EasyTier::Host host;
            NvAddress preferred, lastDirect;
            quint64 enrollmentGeneration;
            int directFailures = 0;
            QJsonObject record;
            {
                QWriteLocker lock(&m_Computer->lock);
                if (m_Computer->directRetryRequested) {
                    retry.invalidate();
                    m_Computer->directRetryRequested = false;
                    m_Computer->directRetryWaiting = false;
                    forceEnrollmentRefresh = true;
                    userRetry = true;
                }
                directFailures = m_Computer->directFailures;
                host = { m_Computer->uuid, m_Computer->serverCert };
                preferred = m_Computer->routes.preferred;
                lastDirect = m_Computer->easyTierAddress;
                enrollmentGeneration = m_Computer->directEnrollmentGeneration;
                m_EnrollmentGeneration = enrollmentGeneration;
            }
            // Credential-store access can block on Keychain or DPAPI. Keep it
            // outside the host lock because the UI reads the same host state.
            record = EasyTier::readRecord(host);
            bool eligible =
                !host.certificate.isNull() && !record.value("config").toObject().isEmpty();
            limitOrdinary = eligible && preferred.isNull() && (userRetry || route);
            skipOrdinary = limitOrdinary && route && attempt.isValid() && !recheck;
            if (eligible && !lastDirect.isNull()) {
                route = EasyTier::current(host);
                // Only automatic mode can reuse the direct route ahead of the
                // ordinary candidates. A preference still allows fallback below.
                if (route && preferred.isNull() && (wasOnline || recovery)) {
                    if (recheck) {
                        measured.start();
                        online = tryNearbyHost(stateChanged);
                    }
                    if (!online)
                        online = tryPollComputer(&nam, route->endpoint, stateChanged, true);
                    if (online)
                        attempt.invalidate();
                    else if (recovery < 3 && route->running()) {
                        // Keep the app list open through a short hole-punch interruption.
                        // Do not publish a stale route as ready while it recovers.
                        pollDelayMs = RECOVERY_DELAYS_MS[recovery++];
                        skipOrdinary = recovering = true;
                    }
                }
            }
#endif
            const auto candidates = online || skipOrdinary ? QVector<NvAddress>()
                                                           : m_Computer->connectionOrder(recheck);
            if (recheck)
                measured.start();
            ReconnectBudget ordinaryBudget(600);
            for (int i = 0; i < (wasOnline ? TRIES_BEFORE_OFFLINING : 1) && !online; i++) {
                for (const auto& address : candidates) {
                    if (isInterruptionRequested()) {
                        return;
                    }

                    if (limitOrdinary && ordinaryBudget.stopped())
                        break;
                    if (tryPollComputer(&nam, address, stateChanged, false,
                                        limitOrdinary ? &ordinaryBudget : nullptr)) {
                        if (!wasOnline) {
                            qInfo() << m_Computer->name << "is now online at" << m_Computer->activeAddress.toString();
                        }
                        online = true;
                        break;
                    }
                }
            }

#ifdef HAVE_EASYTIER
            if (isInterruptionRequested())
                return;
            bool attemptFailed = false;
            bool coreRunning = false;
            NvAddress pairedLan;
            quint16 httpsPort = 0;
            {
                QReadLocker lock(&m_Computer->lock);
                if (online && eligible && m_Computer->easyTierAddress.isNull() &&
                    m_Computer->pairState == NvComputer::PS_PAIRED &&
                    m_Computer->serverCert == host.certificate &&
                    EasyTier::onLan(m_Computer->activeAddress)) {
                    pairedLan = m_Computer->activeAddress;
                    httpsPort = m_Computer->activeHttpsPort;
                }
            }
            if (pairedLan.isNull())
                lastSyncAddress = {};
            if (!recovering)
                recovery = 0;
            if (online && m_Computer->easyTierAddress.isNull()) {
                route.reset();
                attempt.invalidate();
                patientAttempt = userRetry = false;
                retry.invalidate();
                const bool refreshDue = pairedLan != lastSyncAddress &&
                                        (!enrollment.isValid() || enrollment.elapsed() >= 5000);
                if (!pairedLan.isNull() && (forceEnrollmentRefresh || refreshDue)) {
                    enrollment.start();
                    forceEnrollmentRefresh = false;
                    lastSyncAddress = pairedLan;
                    auto status = EasyTier::Status::Unavailable;
                    try {
                        NvHTTP http(pairedLan, httpsPort, host.certificate, true, &nam, host.uuid);
                        status = EasyTier::syncEnrollment(host, http, record).status;
                    } catch (...) { /* Optional host API. */
                    }
                    QWriteLocker lock(&m_Computer->lock);
                    if (m_Computer->directEnrollmentGeneration == enrollmentGeneration) {
                        m_Computer->directRevoked = status == EasyTier::Status::Revoked;
                        if (m_Computer->directRevoked)
                            eligible = false;
                        m_Computer->directDiscoveryRefreshError =
                            !m_Computer->directRevoked && status != EasyTier::Status::Saved;
                    }
                }
            } else if (!online && eligible && !recovering) {
                // A foreground opener joins the running probe and extends its
                // original deadline. Repeated clicks never reset that deadline.
                const int delays =
                    int(sizeof(DIRECT_RETRY_DELAYS_MS) / sizeof(DIRECT_RETRY_DELAYS_MS[0]));
                const int delay = DIRECT_RETRY_DELAYS_MS[qBound(0, directFailures - 1, delays - 1)];
                if (userRetry || !retry.isValid() || retry.elapsed() >= delay) {
                    if (userRetry) {
                        patientAttempt = true;
                    }
                    userRetry = false;
                    retry.invalidate();
                    if (!route) {
                        route = EasyTier::acquire(host, &portsInUse);
                        if (route) {
                            attempt.start();
                            qInfo() << "Remote probe started"
                                    << (patientAttempt ? "foreground" : "background");
                        }
                    } else if (!attempt.isValid()) {
                        // Start a new discovery window after a warm route went away.
                        attempt.start();
                    }
                    if (route && !isInterruptionRequested()) {
                        const int window =
                            patientAttempt ? DIRECT_ATTEMPT_PATIENT_MS : DIRECT_ATTEMPT_MS;
                        if (attempt.elapsed() < window) {
                            ReconnectBudget remaining(
                                int(window + (patientAttempt ? 0 : 2000) - attempt.elapsed()));
                            online = tryPollComputer(&nam, route->endpoint, stateChanged, true,
                                                     &remaining);
                        }
                        if (online) {
                            qInfo() << "Remote route verified in" << attempt.elapsed() << "ms";
                            attempt.invalidate();
                        }
                    }
                    if (!route || (attempt.isValid() &&
                                   attempt.elapsed() >= (patientAttempt ? DIRECT_ATTEMPT_PATIENT_MS
                                                                        : DIRECT_ATTEMPT_MS))) {
                        attemptFailed = true;
                        coreRunning = route && route->running();
                        route.reset();
                        attempt.invalidate();
                        patientAttempt = false;
                        retry.start();
                    }
                }
            } else if (!eligible) {
                route.reset();
                attempt.invalidate();
                retry.invalidate();
                userRetry = patientAttempt = false;
            }
            if (online)
                userRetry = patientAttempt = false;
            if (route && !online && !recovering)
                pollDelayMs = patientAttempt ? 300 : 750;
            bool directChanged = false;
            {
                QWriteLocker lock(&m_Computer->lock);
                if (isInterruptionRequested())
                    return;
                if (m_Computer->directEnrollmentGeneration != enrollmentGeneration) {
                    lock.unlock();
                    route.reset();
                    retry.invalidate();
                    attempt.invalidate();
                    recovery = 0;
                    patientAttempt = userRetry = false;
                    if (stateChanged)
                        emit computerStateChanged(m_Computer);
                    continue;
                }
                // Publish the failure and its cause together, even if the core
                // could not start and directConnecting never changed.
                if (attemptFailed) {
                    m_Computer->recordDirectFailure(coreRunning);
                    stateChanged = true;
                }
                m_Computer->directPortsInUse = eligible && portsInUse && !online;
                m_Computer->directRetryWaiting = eligible && !online && retry.isValid();
                // A held route while offline is an attempt in progress; let the
                // card say so instead of just showing the host as offline.
                const bool connecting = route && !online;
                directChanged = connecting != m_Computer->directConnecting ||
                                eligible != m_Computer->directEnrolled;
                m_Computer->directEnrolled = eligible;
                m_Computer->directConnecting = connecting;
                if (online || !eligible)
                    m_Computer->resetDirectFailures();
            }
            stateChanged |= directChanged;
#endif
            if (isInterruptionRequested())
                return;
            const auto unavailable = recovering ? NvComputer::CS_UNKNOWN : NvComputer::CS_OFFLINE;
            bool fetchApps;
            ++pollsSinceLastAppListFetch;
            {
                QWriteLocker hostLock(&m_Computer->lock);
                if (m_Revision != m_Computer->addressRevision || isInterruptionRequested())
                    continue;
                if (!online && m_Computer->state != unavailable) {
                    m_Computer->state = unavailable;
                    m_Computer->qualityAge.invalidate();
                    ++m_Computer->pathRevision;
                    qInfo() << (recovering ? "Remote route interrupted, checking again"
                                           : "Host is offline");
                    stateChanged = true;
                }
                fetchApps = m_Computer->state == NvComputer::CS_ONLINE &&
                            m_Computer->pairState == NvComputer::PS_PAIRED &&
                            (!m_Computer->appListReady() ||
                             pollsSinceLastAppListFetch >= POLLS_PER_APPLIST_FETCH);
            }

            // Grab the applist if it's empty or it's been long enough that we need to refresh
            if (fetchApps) {
                // Notify prior to the app list poll since it may take a while, and we don't
                // want to delay onlining of a machine, especially if we already have a cached list.
                if (stateChanged) {
                    emit computerStateChanged(m_Computer);
                    stateChanged = false;
                }

                const bool fetched = updateAppList(&nam, stateChanged);
                if (fetched)
                    pollsSinceLastAppListFetch = 0;
            }

            if (stateChanged) {
                // Tell anyone listening that we've changed state
                emit computerStateChanged(m_Computer);
            }

            // Wait a bit to poll again, but do it in 100 ms chunks
            // so we can be interrupted reasonably quickly.
            // FIXME: QWaitCondition would be better.
            for (int i = 0; i < pollDelayMs && !isInterruptionRequested(); i += 100) {
                QThread::msleep(100);
                QReadLocker lock(&m_Computer->lock);
#ifdef HAVE_EASYTIER
                if (m_Computer->directRetryRequested)
                    break;
#endif
                if (m_Computer->addressRevision != addressRevision ||
                    m_Computer->discoveryRevision != discovery) {
                    break;
                }
            }
        }
    }

signals:
    void computerStateChanged(NvComputer* computer);

private:
    quint32 m_Revision = 0;
    NvComputer* m_Computer;
};

ComputerManager::ComputerManager(StreamingPreferences* prefs)
    : m_Prefs(prefs),
      m_PollingRef(0),
      m_MdnsBrowser(nullptr),
      m_CompatFetcher(nullptr),
      m_NeedsDelayedFlush(false)
{
    QSettings settings;

    // If there's a hosts backup copy, we must have failed to commit
    // a previous update before exiting. Restore the backup now.
    int hosts = settings.beginReadArray(SER_HOSTS_BACKUP);
    if (hosts == 0) {
        // If there's no host backup, read from the primary location.
        settings.endArray();
        hosts = settings.beginReadArray(SER_HOSTS);
    }

    // Inflate our hosts from QSettings
    for (int i = 0; i < hosts; i++) {
        settings.setArrayIndex(i);
        NvComputer* computer = new NvComputer(settings);
        m_KnownHosts[computer->uuid] = computer;
        m_LastSerializedHosts[computer->uuid] = *computer;
    }
    settings.endArray();

    // Fetch latest compatibility data asynchronously
    m_CompatFetcher.start();

    // Start the delayed flush thread to handle saveHosts() calls
    m_DelayedFlushThread = new DelayedFlushThread(this);
    m_DelayedFlushThread->start();

    // To quit in a timely manner, we must block additional requests
    // after we receive the aboutToQuit() signal. This is necessary
    // because NvHTTP uses aboutToQuit() to abort requests in progress
    // while quitting, however this is a one time signal - additional
    // requests would not be aborted and block termination.
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, &ComputerManager::handleAboutToQuit);
}

ComputerManager::~ComputerManager()
{
    cancelQualityProbe();
#ifdef HAVE_EASYTIER
    if (m_Invitation) {
        m_Invitation->cancel();
        m_Invitation->wait();
    }
#endif
    // Stop the delayed flush thread before acquiring the lock in write mode
    // to avoid deadlocking with a flush that needs the lock in read mode.
    {
        // Wake the delayed flush thread
        m_DelayedFlushThread->requestInterruption();
        m_DelayedFlushCondition.wakeOne();

        // Wait for it to terminate (and finish any pending flush)
        m_DelayedFlushThread->wait();
        delete m_DelayedFlushThread;

        // Delayed flushes should have completed by now
        Q_ASSERT(!m_NeedsDelayedFlush);
    }

    QWriteLocker lock(&m_Lock);

    m_MdnsServices.clear(); // Watchers are owned by the browser.

    // Delete the browser to stop discovery
    delete m_MdnsBrowser;
    m_MdnsBrowser = nullptr;

    // Interrupt polling
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }

    // Delete all polling entries (and associated threads)
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        delete entry;
    }

    // Destroy all NvComputer objects now that polling is halted
    for (NvComputer* computer : std::as_const(m_KnownHosts)) {
        delete computer;
    }
}

void DelayedFlushThread::run() {
    for (;;) {
        // Wait for a delayed flush request or an interruption
        {
            QMutexLocker locker(&m_ComputerManager->m_DelayedFlushMutex);

            while (!QThread::currentThread()->isInterruptionRequested() && !m_ComputerManager->m_NeedsDelayedFlush) {
                m_ComputerManager->m_DelayedFlushCondition.wait(&m_ComputerManager->m_DelayedFlushMutex);
            }

            // Bail without flushing if we woke up for an interruption alone.
            // If we have both an interruption and a flush request, do the flush.
            if (!m_ComputerManager->m_NeedsDelayedFlush) {
                Q_ASSERT(QThread::currentThread()->isInterruptionRequested());
                break;
            }

            // Reset the delayed flush flag to ensure any racing saveHosts() call will set it again
            m_ComputerManager->m_NeedsDelayedFlush = false;

            // Update the last serialized hosts map under the delayed flush mutex
            QReadLocker hostsLock(&m_ComputerManager->m_Lock);
            m_ComputerManager->m_LastSerializedHosts.clear();
            for (const NvComputer* computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                // Copy the current state of the NvComputer to allow us to check later if we need
                // to serialize it again when attribute updates occur.
                QReadLocker computerLock(&computer->lock);
                m_ComputerManager->m_LastSerializedHosts[computer->uuid] = *computer;
            }
        }

        // Perform the flush
        {
            QSettings settings;

            // First, write to the backup location
            settings.beginWriteArray(SER_HOSTS_BACKUP);
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                int i = 0;
                for (const NvComputer* computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    settings.setArrayIndex(i++);
                    computer->serialize(settings, false);
                }
            }
            settings.endArray();

            // Next, write to the primary location
            settings.remove(SER_HOSTS);
            settings.beginWriteArray(SER_HOSTS);
            {
                QReadLocker lock(&m_ComputerManager->m_Lock);
                int i = 0;
                for (const NvComputer* computer : std::as_const(m_ComputerManager->m_KnownHosts)) {
                    settings.setArrayIndex(i++);
                    computer->serialize(settings, true);
                }
            }
            settings.endArray();

            // Finally, delete the backup copy
            settings.remove(SER_HOSTS_BACKUP);
        }
    }
}

void ComputerManager::saveHosts()
{
    Q_ASSERT(m_DelayedFlushThread != nullptr && m_DelayedFlushThread->isRunning());

    // Punt to a worker thread because QSettings on macOS can take ages (> 500 ms)
    // to persist our host list to disk (especially when a host has a bunch of apps).
    QMutexLocker locker(&m_DelayedFlushMutex);
    m_NeedsDelayedFlush = true;
    m_DelayedFlushCondition.wakeOne();
}

void ComputerManager::startPolling()
{
    QWriteLocker lock(&m_Lock);

    if (++m_PollingRef > 1) {
        return;
    }

    if (m_Prefs->enableMdns) {
        // Start an MDNS query for GameStream hosts
        m_MdnsServer.reset(new QMdnsEngine::Server());
        auto* cache = new QMdnsEngine::Cache(m_MdnsServer.data());
        m_MdnsBrowser =
            new QMdnsEngine::Browser(m_MdnsServer.data(), "_nvstream._tcp.local.", cache);
        auto resolveService = [this, cache](const QMdnsEngine::Service& service) {
            auto& watcher = m_MdnsServices[service.name()];
            if (watcher && watcher->matches(service))
                return;
            delete watcher;
            watcher = new MdnsServiceWatcher(service, cache, m_MdnsBrowser);
            connect(watcher, &MdnsServiceWatcher::addressesChanged, this,
                    &ComputerManager::handleMdnsServiceResolved);
            connect(watcher, &MdnsServiceWatcher::queryRequested, m_MdnsServer.data(),
                    &QMdnsEngine::Server::sendMessageToAll);
            watcher->start();
        };
        connect(m_MdnsBrowser, &QMdnsEngine::Browser::serviceAdded, this, resolveService);
        // Run after Browser so a service created by this very packet also
        // sees the packet's addresses before a later cache flush.
        connect(m_MdnsServer.data(), &QMdnsEngine::Server::messageReceived, m_MdnsBrowser,
                [this](const QMdnsEngine::Message& message) {
                    for (auto* watcher : std::as_const(m_MdnsServices))
                        watcher->observe(message);
                });
        connect(m_MdnsBrowser, &QMdnsEngine::Browser::serviceUpdated, this, resolveService);
        connect(m_MdnsBrowser, &QMdnsEngine::Browser::serviceRemoved, this,
                [this](const QMdnsEngine::Service& service) {
                    delete m_MdnsServices.take(service.name());
                });
    }
    else {
        qWarning() << "mDNS is disabled by user preference";
    }

    // Start polling threads for each known host
    QMapIterator<QString, NvComputer*> i(m_KnownHosts);
    while (i.hasNext()) {
        i.next();
        startPollingComputer(i.value());
    }
}

// Must hold m_Lock for write
void ComputerManager::startPollingComputer(NvComputer* computer)
{
#ifdef HAVE_EASYTIER
    if (computer->uuid == m_InvitingUuid)
        return;
#endif
    if (m_PollingRef == 0) {
        return;
    }

    ComputerPollingEntry* pollingEntry;

    if (!m_PollEntries.contains(computer->uuid)) {
        pollingEntry = m_PollEntries[computer->uuid] = new ComputerPollingEntry();
    }
    else {
        pollingEntry = m_PollEntries[computer->uuid];
    }

    if (!pollingEntry->isActive()) {
        PcMonitorThread* thread = new PcMonitorThread(computer);
        connect(thread, &PcMonitorThread::computerStateChanged, this,
                &ComputerManager::handleComputerStateChanged);
        pollingEntry->setActiveThread(thread);
        thread->start();
    }
}

void ComputerManager::handleMdnsServiceResolved(QObject* batch, quint16 port,
                                                const QVector<QHostAddress>& addresses,
                                                const QVector<QHostAddress>& candidates)
{
    // Keep the legacy WAN hint even on IPv4-only networks. Only the
    // endpoint that answers serverinfo enters the verified discovery list.
    NvAddress advertisedIpv6;
    for (const auto& ip : addresses) {
        if (ip.isInSubnet(QHostAddress("2000::"), 3) &&
            !ip.isInSubnet(QHostAddress("2002::"), 16) &&
            !ip.isInSubnet(QHostAddress("2001::"), 32)) {
            advertisedIpv6 = NvAddress(ip, port);
            break;
        }
    }
    const auto endpoints = HostRoute::discoveryCandidates(addresses, port);
    // Resolve each endpoint independently. A shared DNS name is not proof
    // that two responders have the same UUID or paired certificate.
    const HostRoute::Discovery discovery{ ++m_DiscoverySequence, endpoints, advertisedIpv6, {} };
    const auto checks = HostRoute::discoveryCandidates(candidates, port);
    for (const auto& endpoint : checks)
        addNewHost(endpoint, discovery, batch);
}

void ComputerManager::saveHost(NvComputer *computer)
{
    // If no serializable properties changed, don't bother saving hosts
    QMutexLocker lock(&m_DelayedFlushMutex);
    QReadLocker computerLock(&computer->lock);
    if (!m_LastSerializedHosts.value(computer->uuid).isEqualSerialized(*computer)) {
        // Queue a request for a delayed flush to QSettings outside of the lock
        computerLock.unlock();
        lock.unlock();
        saveHosts();
    }
}

void ComputerManager::handleComputerStateChanged(NvComputer* computer)
{
    {
        QReadLocker lock(&m_Lock);
        if (!m_KnownHosts.values().contains(computer))
            return;
    }
    emit computerStateChanged(computer);
    emit hostAddressStatusChanged(computer->uuid);

    if (computer->pendingQuit && computer->currentGameId == 0) {
        computer->pendingQuit = false;
        emit quitAppCompleted(QVariant());
    }

    // Save updates to this host
    saveHost(computer);
}

QVector<NvComputer*> ComputerManager::getComputers()
{
    QReadLocker lock(&m_Lock);
    return sortedComputersLocked();
}

QVector<NvComputer*> ComputerManager::sortedComputersLocked() const
{
    // Snapshot each sort key once. Polling may rename a host during the sort.
    auto hosts = QVector<NvComputer*>::fromList(m_KnownHosts.values());
    QHash<const NvComputer*, QString> names;
    for (auto* host : hosts) {
        QReadLocker lock(&host->lock);
        names.insert(host, host->name.toLower());
    }
    std::stable_sort(hosts.begin(), hosts.end(),
                     [&names](const NvComputer* host1, const NvComputer* host2) {
                         return names.value(host1) < names.value(host2);
                     });
    return hosts;
}

class DeferredHostDeletionTask : public QRunnable
{
public:
    DeferredHostDeletionTask(ComputerManager* cm, NvComputer* computer)
        : m_Computer(computer),
          m_ComputerManager(cm) {}

    void run()
    {
        ComputerPollingEntry* pollingEntry;

        // Only do the minimum amount of work while holding the writer lock.
        // We must release it before calling saveHosts().
        {
            QWriteLocker lock(&m_ComputerManager->m_Lock);

            pollingEntry = m_ComputerManager->m_PollEntries.take(m_Computer->uuid);

            m_ComputerManager->m_KnownHosts.remove(m_Computer->uuid);
        }

        // Persist the new host list with this computer deleted
        m_ComputerManager->saveHosts();

        // Delete the polling entry first. This will stop all polling threads too.
        delete pollingEntry;

#ifdef HAVE_EASYTIER
        EasyTier::forget(m_Computer->uuid);
#endif
        // Delete cached box art
        BoxArtManager::deleteBoxArt(m_Computer);

        // Delete pairname mapping
        NvComputer::savePairname(m_Computer->uuid, QString());

        // Finally, delete the computer itself. This must be done
        // last because the polling thread might be using it.
        delete m_Computer;
    }

private:
    NvComputer* m_Computer;
    ComputerManager* m_ComputerManager;
};

void ComputerManager::deleteHost(NvComputer* computer)
{
#ifdef HAVE_EASYTIER
    if (m_Invitation && computer->uuid == m_InvitingUuid)
        m_Invitation->cancel();
#endif
    // Punt to a worker thread to avoid stalling the
    // UI while waiting for the polling thread to die
    QThreadPool::globalInstance()->start(new DeferredHostDeletionTask(this, computer));
}

void ComputerManager::renameHost(NvComputer* computer, QString name)
{
    {
        QWriteLocker lock(&computer->lock);

        computer->name = name;
        computer->hasCustomName = true;
    }

    // Notify the UI of the state change
    handleComputerStateChanged(computer);
}

void ComputerManager::clientSideAttributeUpdated(NvComputer* computer)
{
    // Notify the UI of the state change
    handleComputerStateChanged(computer);
}

void ComputerManager::handleAboutToQuit()
{
    cancelQualityProbe();
    respondToInvitation(false);
    QReadLocker lock(&m_Lock);

    // Interrupt polling threads immediately, so they
    // avoid making additional requests while quitting
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }
}

class PendingPairingTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    PendingPairingTask(ComputerManager* computerManager, NvComputer* computer, QString pin)
        : m_ComputerManager(computerManager),
          m_Computer(computer),
          m_Pin(pin)
    {
        connect(this, &PendingPairingTask::pairingCompleted,
                computerManager, &ComputerManager::pairingCompleted);
    }

signals:
    void pairingCompleted(NvComputer* computer, QString error);

private:
    void run()
    {
        NvPairingManager pairingManager(m_Computer);

        try {
           NvPairingManager::PairState result = pairingManager.pair(m_Computer->appVersion, m_Pin, m_Computer->serverCert);
           switch (result)
           {
           case NvPairingManager::PairState::PIN_WRONG:
               emit pairingCompleted(m_Computer, tr("The PIN from the PC didn't match. Please try again."));
               break;
           case NvPairingManager::PairState::CERTIFICATE_CHANGED:
           case NvPairingManager::PairState::FAILED:
               if (m_Computer->currentGameId != 0) {
                   emit pairingCompleted(m_Computer, tr("You cannot pair while a previous session is still running on the host PC. Quit any running games or reboot the host PC, then try pairing again."));
               }
               else {
                   emit pairingCompleted(m_Computer, tr("Pairing failed. Please try again."));
               }
               break;
           case NvPairingManager::PairState::ALREADY_IN_PROGRESS:
               emit pairingCompleted(m_Computer, tr("Another pairing attempt is already in progress."));
               break;
           case NvPairingManager::PairState::PAIRED: {
               // Only a completed PIN exchange resets a forgotten lock.
               // Deleting or rediscovering the host must not bypass it.
               const bool reset = StreamLock::resetAfterPairing(m_Computer->uuid);
               // Persist the newly pinned server certificate for this host
               m_ComputerManager->saveHost(m_Computer);

               emit pairingCompleted(m_Computer, nullptr);
               if (!reset)
                   emit m_ComputerManager->streamLockResetFailed(StreamLock::resetWarning());
               break;
           }
           }
        } catch (const GfeHttpResponseException& e) {
            emit pairingCompleted(m_Computer, tr("GeForce Experience returned error: %1").arg(e.toQString()));
        } catch (const QtNetworkReplyException& e) {
            emit pairingCompleted(m_Computer, e.toQString());
        }
    }

    ComputerManager* m_ComputerManager;
    NvComputer* m_Computer;
    QString m_Pin;
};

QObject* ComputerManager::streamLockFor(const QString& uuid)
{
    QReadLocker lock(&m_Lock);
    auto* host = m_KnownHosts.value(uuid);
    if (!host || uuid.isEmpty())
        return nullptr;
    QReadLocker hostLock(&host->lock);
    if (!host->canManageStreamLock())
        return nullptr;
    // The invoking QML dialog owns this snapshot, not the polling host.
    return new StreamLock(uuid, host->name);
}

QVariantMap ComputerManager::directConnectionStatus(QString uuid)
{
#ifdef HAVE_EASYTIER
    QReadLocker lock(&m_Lock);
    if (auto computer = m_KnownHosts.value(uuid)) {
        QReadLocker hostLock(&computer->lock);
        if (computer->serverCert.isNull())
            return {};
        const auto record = EasyTier::readRecord({ uuid, computer->serverCert });
        const bool online = computer->state == NvComputer::CS_ONLINE;
        const bool lan = online && EasyTier::onLan(computer->activeAddress);
        const bool enrolled = !record.value("config").toObject().isEmpty();
        QString state;
        if (enrolled && computer->directDiscoveryRefreshError && lan) {
            state = "discoveryError";
        } else if (enrolled) {
            if (online && !computer->easyTierAddress.isNull() &&
                computer->easyTierAddress == computer->activeAddress)
                state = "direct";
            else if (online)
                state = lan ? "lan" : "ready";
            else if (computer->directRetryWaiting && computer->directPortsInUse)
                state = "portConflict";
            else
                state = computer->directRetryWaiting ? "retrying" : "searching";
        } else {
            state = computer->directRevoked ? "revoked" : "disabled";
        }

        return { { "name", computer->name },
                 { "state", state },
                 { "failures", computer->directProbeFailures },
                 { "generation", QString::number(computer->directEnrollmentGeneration) },
                 { "canDisable", enrolled } };
    }
#else
    Q_UNUSED(uuid)
#endif
    return {};
}

void ComputerManager::retryDirectConnection(QString uuid)
{
#ifdef HAVE_EASYTIER
    QReadLocker lock(&m_Lock);
    if (auto computer = m_KnownHosts.value(uuid)) {
        QWriteLocker hostLock(&computer->lock);
        computer->directRetryRequested = true;
        computer->directRetryWaiting = false;
        computer->directListFailed = false;
    }
#else
    Q_UNUSED(uuid)
#endif
}

bool ComputerManager::disableDirectConnection(QString uuid, QString generation)
{
#ifdef HAVE_EASYTIER
    QReadLocker lock(&m_Lock);
    if (auto computer = m_KnownHosts.value(uuid)) {
        QWriteLocker hostLock(&computer->lock);
        if (uuid == m_InvitingUuid ||
            generation != QString::number(computer->directEnrollmentGeneration) ||
            !EasyTier::forget(uuid))
            return false;
        computer->clearDirectEnrollmentLocked();
        hostLock.unlock();
        lock.unlock();
        handleComputerStateChanged(computer);
        return true;
    }
#else
    Q_UNUSED(uuid)
    Q_UNUSED(generation)
#endif
    return false;
}

bool ComputerManager::invitationsSupported() const
{
#ifdef HAVE_EASYTIER
    return true;
#else
    return false;
#endif
}

QString ComputerManager::startInvitation(const QString& link, const QString& expectedUuid)
{
#ifdef HAVE_EASYTIER
    if (m_Invitation)
        return "busy";
    EasyTier::Invitation invitation;
    const auto error =
        EasyTier::parseInvitation(link.trimmed(), QDateTime::currentSecsSinceEpoch(), invitation);
    if (error == EasyTier::InviteError::Expired)
        return "expired";
    if (error == EasyTier::InviteError::Clock)
        return "clock";
    if (error != EasyTier::InviteError::None)
        return "invalid";
    if (!expectedUuid.isEmpty() && expectedUuid != invitation.uuid)
        return "wrongHost";

    QWriteLocker lock(&m_Lock);
    auto* computer = m_KnownHosts.value(invitation.uuid);
    if (!expectedUuid.isEmpty() && !computer)
        return "wrongHost";
    QSslCertificate prior;
    if (computer) {
        QReadLocker hostLock(&computer->lock);
        prior = computer->serverCert;
    }
    m_InvitingUuid = invitation.uuid;
    if (auto entry = m_PollEntries.value(m_InvitingUuid))
        entry->interrupt();
    auto* task = new RemoteInvitation(this, std::move(invitation), prior);
    m_Invitation = task;
    connect(task, &RemoteInvitation::progress, this, [this, task](QString phase, QString detail) {
        if (m_Invitation == task && !task->cancelled())
            emit invitationChanged(phase, detail);
    });
    connect(task, &QThread::finished, this, [this, task] {
        const auto uuid = m_InvitingUuid;
        const auto result = task->result();
        const bool cancelled = task->cancelled();
        m_Invitation = nullptr;
        task->deleteLater();
        NvComputer* computer;
        {
            QWriteLocker lock(&m_Lock);
            m_InvitingUuid.clear();
            computer = m_KnownHosts.value(uuid);
            if (computer) {
                if (result == "saved") {
                    QWriteLocker hostLock(&computer->lock);
                    // The prior endpoint may belong to the interrupted monitor. Wait
                    // for a verified poll with the new grant before opening the list.
                    computer->state = NvComputer::CS_UNKNOWN;
                    computer->qualityAge.invalidate();
                    ++computer->pathRevision;
                    computer->directListFailed = false;
                    computer->directRetryWaiting = false;
                    computer->directEnrolled = true;
                    ++computer->directEnrollmentGeneration;
                    computer->directRevoked = false;
                    computer->directDiscoveryRefreshError = false;
                    computer->directRetryRequested = true;
                    computer->resetDirectFailures();
                }
                startPollingComputer(computer);
            }
        }
        if (computer)
            handleComputerStateChanged(computer);
        if (!cancelled)
            emit invitationChanged(result, uuid);
    });
    task->start();
    return {};
#else
    Q_UNUSED(link)
    Q_UNUSED(expectedUuid)
    return "unsupported";
#endif
}

void ComputerManager::respondToInvitation(bool proceed)
{
#ifdef HAVE_EASYTIER
    if (m_Invitation) {
        if (proceed)
            m_Invitation->proceed();
        else
            m_Invitation->cancel();
    }
#else
    Q_UNUSED(proceed)
#endif
}

QVariantMap ComputerManager::remoteOpenStatus(const QString& uuid)
{
    QReadLocker hostsLock(&m_Lock);
    const auto hosts = sortedComputersLocked();
    for (int i = 0; i < hosts.size(); ++i) {
        const auto host = hosts[i];
        QReadLocker lock(&host->lock);
        if (host->uuid == uuid) {
            const bool verified = host->state == NvComputer::CS_ONLINE &&
                                  host->pairState == NvComputer::PS_PAIRED &&
                                  !host->serverCert.isNull();
            const bool ready = verified && host->appListReady();
            return { { "index", ready ? i : -1 },
                     { "name", host->name },
                     { "verified", verified },
                     { "failures", host->directProbeFailures },
                     { "direct", verified && !host->easyTierAddress.isNull() },
                     { "failed", (host->directRetryWaiting || host->directListFailed) &&
                                     !host->directRetryRequested },
                     { "conflict", host->directPortsInUse } };
        }
    }
    return {};
}

bool ComputerManager::startQualityProbe(const QString& uuid)
{
    cancelQualityProbe();
    QReadLocker hosts(&m_Lock);
    auto* computer = m_KnownHosts.value(uuid);
    if (!computer)
        return false;
    QReadLocker lock(&computer->lock);
    if (!computer->qualityAvailable())
        return false;
    const auto address = computer->activeAddress;
    const auto port = computer->activeHttpsPort;
    const auto cert = computer->serverCert;
    const auto revision = computer->pathRevision;
    const auto addresses = computer->addressRevision;
    const auto generation = computer->directEnrollmentGeneration;
    const bool direct = computer->easyTierAddress == address;
    lock.unlock();
    hosts.unlock();

    const auto network = HostRoute::networkSignature();
#ifdef HAVE_EASYTIER
    // Keep the exact forwarding instance alive for the entire measurement.
    auto lease = direct ? EasyTier::current({ uuid, cert }) : nullptr;
    if (direct && (!lease || lease->endpoint != address))
        return false;
#endif
    auto* probe = new StreamQualityProbe(this, address.address(), port, cert);
    m_QualityProbe = probe;
    connect(probe, &StreamQualityProbe::progress, this, &ComputerManager::qualityProgress);
    connect(probe, &StreamQualityProbe::finished, this, [=](QString error, QVariantMap result) {
        if (m_QualityProbe != probe)
            return;
        m_QualityProbe = nullptr;
        probe->deleteLater();
        bool current = network == HostRoute::networkSignature();
#ifdef HAVE_EASYTIER
        current = current && (!lease || lease->running());
#endif
        QReadLocker guard(&m_Lock);
        auto* host = m_KnownHosts.value(uuid);
        if (current && host) {
            QWriteLocker writer(&host->lock);
            current = host->qualityAvailable() && host->pathRevision == revision &&
                      host->addressRevision == addresses && host->serverCert == cert &&
                      host->directEnrollmentGeneration == generation &&
                      host->activeAddress == address && host->activeHttpsPort == port &&
                      (host->easyTierAddress == address) == direct;
            if (current && error.isEmpty()) {
                result.insert("token", QUuid::createUuid().toString(QUuid::WithoutBraces));
                host->quality = result;
                host->qualityNetwork = network;
#ifdef HAVE_EASYTIER
                host->qualityRoute = lease;
#endif
                host->qualityAge.start();
            }
        } else {
            current = false;
        }
        guard.unlock();
        if (current && error.isEmpty())
            emit computerStateChanged(host);
        emit qualityFinished(current ? error : QStringLiteral("changed"),
                             current ? result : QVariantMap());
    });
    probe->start();
    return true;
}

void ComputerManager::cancelQualityProbe()
{
    if (m_QualityProbe) {
        m_QualityProbe->cancel();
        m_QualityProbe->deleteLater();
        m_QualityProbe = nullptr;
    }
}

bool ComputerManager::qualityResultCurrent(const QString& uuid, const QString& token)
{
    const auto network = HostRoute::networkSignature();
    QReadLocker hosts(&m_Lock);
    auto* host = m_KnownHosts.value(uuid);
    if (!host || token.isEmpty())
        return false;
    QReadLocker lock(&host->lock);
    if (!host->qualityFresh() || host->qualityNetwork != network ||
        host->quality.value("token").toString() != token)
        return false;
#ifdef HAVE_EASYTIER
    if (host->easyTierAddress == host->activeAddress) {
        const auto route = host->qualityRoute.lock();
        const auto cert = host->serverCert;
        lock.unlock();
        hosts.unlock();
        return route && route == EasyTier::current({ uuid, cert });
    }
#endif
    return true;
}

void ComputerManager::pairHost(NvComputer* computer, QString pin)
{
    // Punt to a worker thread to avoid stalling the
    // UI while waiting for pairing to complete
    PendingPairingTask* pairing = new PendingPairingTask(this, computer, pin);
    QThreadPool::globalInstance()->start(pairing);
}

class PendingQuitTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    PendingQuitTask(ComputerManager* computerManager, NvComputer* computer)
        : m_Computer(computer)
    {
        connect(this, &PendingQuitTask::quitAppFailed,
                computerManager, &ComputerManager::quitAppCompleted);
    }

signals:
    void quitAppFailed(QString error);

private:
    void run()
    {
        NvHTTP http(m_Computer);

        try {
            if (m_Computer->currentGameId != 0) {
                http.quitApp();
            }
        } catch (const GfeHttpResponseException& e) {
            {
                QWriteLocker lock(&m_Computer->lock);
                m_Computer->pendingQuit = false;
            }
            if (e.getStatusCode() == 599) {
                // 599 is a special code we make a custom message for
                emit quitAppFailed(tr("The running game wasn't started by this PC. "
                                      "You must quit the game on the host PC manually or use the device that originally started the game."));
            }
            else {
                emit quitAppFailed(e.toQString());
            }
        } catch (const QtNetworkReplyException& e) {
            {
                QWriteLocker lock(&m_Computer->lock);
                m_Computer->pendingQuit = false;
            }
            emit quitAppFailed(e.toQString());
        }
    }

    NvComputer* m_Computer;
};

void ComputerManager::quitRunningApp(NvComputer* computer)
{
    QWriteLocker lock(&computer->lock);
    computer->pendingQuit = true;

    PendingQuitTask* quit = new PendingQuitTask(this, computer);
    QThreadPool::globalInstance()->start(quit);
}

void ComputerManager::stopPollingAsync()
{
    QWriteLocker lock(&m_Lock);

    Q_ASSERT(m_PollingRef > 0);
    if (--m_PollingRef > 0) {
        return;
    }

    m_MdnsServices.clear(); // Watchers are owned by the browser.

    // Delete the browser and server to stop discovery and refresh polling
    delete m_MdnsBrowser;
    m_MdnsBrowser = nullptr;
    m_MdnsServer.reset();

    // Interrupt all threads, but don't wait for them to terminate
    for (ComputerPollingEntry* entry : std::as_const(m_PollEntries)) {
        entry->interrupt();
    }
}

QVariantMap ComputerManager::hostAddressStatus(const QString& uuid)
{
    QReadLocker hosts(&m_Lock);
    const auto* computer = m_KnownHosts.value(uuid);
    if (!computer) {
        return {};
    }
    QReadLocker lock(&computer->lock);
    // Temporary direct endpoints and retired addresses can still be in use,
    // but must not become selectable or be written to the manual address list.
    const auto& active = computer->activeAddress;
    const bool online = computer->state == NvComputer::CS_ONLINE && !active.isNull();
    QStringList tested;
    for (const auto& address : computer->m_TestedAddresses) {
        tested.append(address.toString());
    }
    return { { "current", online ? active.toString() : QString() },
             { "direct", online && active == computer->easyTierAddress },
             { "tested", tested } };
}

QString ComputerManager::normalizeHostAddress(const QString& input) const
{
    const NvAddress address = NvAddress::parse(input);
    return address.isNull() ? QString() : address.toString();
}

bool ComputerManager::saveHostAddresses(const QString& uuid, quint32 revision,
                                        const QVariantList& manual, const QString& preferred)
{
    HostAddresses updated;
    for (const auto& value : manual) {
        const auto item = value.toMap();
        if (!updated.add(NvAddress::parse(item.value("endpoint").toString()),
                         item.value("label").toString())) {
            return false;
        }
    }

    NvComputer* computer;
    {
        QReadLocker hosts(&m_Lock);
        computer = m_KnownHosts.value(uuid);
        if (!computer) {
            return false;
        }
        QWriteLocker lock(&computer->lock);
        if (computer->addressRevision != revision) {
            return false;
        }
        const auto& current = computer->routes;
        updated.discovered = current.discovered;
        const auto active = computer->activeAddress;
        const bool removedActive = current.indexOf(active) >= 0 && updated.indexOf(active) < 0;
        const bool keepActive = !removedActive && !computer->m_RetiredActiveAddress &&
                                active != computer->easyTierAddress;
        const auto available =
            updated.candidates(keepActive ? active : NvAddress(), computer->localAddress,
                               computer->remoteAddress, computer->ipv6Address, false);
        if (!preferred.isEmpty()) {
            updated.preferred = NvAddress::parse(preferred);
            if (updated.preferred.isNull() || (!available.contains(updated.preferred) &&
                                               updated.preferred != current.preferred)) {
                return false;
            }
        }
        if (available.isEmpty() && updated.preferred.isNull()) {
            return false;
        }
        if (current == updated) {
            return true;
        }
        computer->qualityAge.invalidate();
        // Never pair an unverified IP with the previous endpoint's HTTPS port.
        // Polling publishes the new active address and port together after UUID validation.
        const bool resetToAuto = updated.preferred.isNull() && !current.preferred.isNull();
        computer->m_RetiredActiveAddress = !available.contains(active) || resetToAuto;
        computer->routes = updated;
        ++computer->addressRevision;
    }
    clientSideAttributeUpdated(computer);
    return true;
}

void ComputerManager::addNewHostManually(QString address)
{
    const NvAddress endpoint = NvAddress::parse(address);
    if (!endpoint.isNull()) {
        addNewHost(endpoint);
    } else {
        emit computerAddCompleted(false, false);
    }
}

class PendingAddTask : public QObject, public QRunnable
{
    Q_OBJECT

public:
    PendingAddTask(ComputerManager* computerManager, NvAddress address,
                   HostRoute::Discovery discovery)
        : m_ComputerManager(computerManager), m_Discovery(std::move(discovery)), m_Address(address),
          m_Mdns(m_Discovery.sequence != 0), m_AboutToQuit(false)
    {
        connect(this, &PendingAddTask::computerAddCompleted,
                computerManager, &ComputerManager::computerAddCompleted);
        connect(this, &PendingAddTask::computerStateChanged,
                computerManager, &ComputerManager::handleComputerStateChanged);
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
                this, &PendingAddTask::handleAboutToQuit);
    }

signals:
    void endpointUnavailable();

    void computerAddCompleted(QVariant success, QVariant detectedPortBlocking);

    void computerStateChanged(NvComputer* computer);

private:
    void handleAboutToQuit()
    {
        m_AboutToQuit = true;
    }

    QString fetchServerInfo(NvHTTP& http)
    {
        QString serverInfo;

        // Do nothing if we're quitting
        if (m_AboutToQuit) {
            return QString();
        }

        try {
            // There's a race condition between GameStream servers reporting presence over
            // mDNS and the HTTPS server being ready to respond to our queries. To work
            // around this issue, we will issue the request again after a few seconds if
            // we see a ServiceUnavailableError error.
            try {
                serverInfo = http.getServerInfo(NvHTTP::NVLL_VERBOSE);
            } catch (const QtNetworkReplyException& e) {
                if (e.getError() == QNetworkReply::ServiceUnavailableError) {
                    qWarning() << "Retrying request in 5 seconds after ServiceUnavailableError";
                    QThread::sleep(5);
                    serverInfo = http.getServerInfo(NvHTTP::NVLL_VERBOSE);
                    qInfo() << "Retry successful";
                }
                else {
                    // Rethrow other errors
                    throw e;
                }
            }
            return serverInfo;
        } catch (...) {
            if (!m_Mdns) {
                unsigned int portTestResult;

                if (m_ComputerManager->m_Prefs->detectNetworkBlocking) {
                    // We failed to connect to the specified PC. Let's test to make sure this network
                    // isn't blocking Moonlight, so we can tell the user about it.
                    portTestResult = LiTestClientConnectivity("qt.conntest.moonlight-stream.org", 443,
                                                              ML_PORT_FLAG_TCP_47984 | ML_PORT_FLAG_TCP_47989);
                }
                else {
                    portTestResult = 0;
                }

                emit computerAddCompleted(false, portTestResult != 0 && portTestResult != ML_TEST_RESULT_INCONCLUSIVE);
            }
            return QString();
        }
    }

    void run()
    {
        // Use the placeholder UID for the initial poll, then we'll switch to the real one if it's not GFE
        NvHTTP http(m_Address, 0, QSslCertificate(), false);

        qInfo() << "Checking endpoint" << m_Address.toString() << (m_Mdns ? "mDNS" : "manual");

        // Perform initial serverinfo fetch over HTTP since we don't know which cert to use
        QString serverInfo = fetchServerInfo(http);
        if (serverInfo.isEmpty()) {
            if (m_Mdns)
                emit endpointUnavailable();
            return;
        }

        // Create initial newComputer using HTTP serverinfo with no pinned cert
        auto newComputer = std::make_unique<NvComputer>(http, serverInfo);
        if (newComputer->uuid.trimmed().isEmpty()) {
            if (!m_Mdns)
                emit computerAddCompleted(false, false);
            return;
        }
        http.setTrueUid(!newComputer->isNvidiaServerSoftware);
        http.setHostUuid(newComputer->uuid);

        // Only carry the identity across network I/O. The host can be
        // deleted or replaced before the request completes.
        bool known;
        QVector<NvAddress> previousDiscovery;
        {
            QReadLocker lock(&m_ComputerManager->m_Lock);
            auto* existing = m_ComputerManager->m_KnownHosts.value(newComputer->uuid);
            known = existing != nullptr;
            if (existing) {
                QReadLocker hostLock(&existing->lock);
                http.setServerCert(existing->serverCert);
                if (m_Mdns) {
                    previousDiscovery = existing->routes.discovered;
                    m_Discovery.probeSnapshot = existing->verificationRevisionLocked();
                }
            }
        }

        if (known) {
            serverInfo = fetchServerInfo(http);
            if (serverInfo.isEmpty()) {
                if (m_Mdns)
                    emit endpointUnavailable();
                return;
            }
            newComputer = std::make_unique<NvComputer>(http, serverInfo);
        }

        if (m_Mdns) {
            // An interface may still work even when it is not advertised on
            // the link that delivered this answer. At capacity, also check
            // other families and scopes under the same shared budget.
            const QHostAddress current(m_Address.address());
            const bool full = previousDiscovery.size() >= HostAddresses::MaxDiscovered &&
                              !previousDiscovery.contains(m_Address);
            auto keep = [&](const NvAddress& old) {
                const QHostAddress ip(old.address());
                return old == m_Address || m_Discovery.endpoints.contains(old) ||
                       (!full &&
                        (ip.protocol() != current.protocol() || ip.scopeId() != current.scopeId()));
            };
            previousDiscovery.erase(
                std::remove_if(previousDiscovery.begin(), previousDiscovery.end(), keep),
                previousDiscovery.end());
            ReconnectBudget budget(600);
            auto remaining = previousDiscovery.size();
            for (const auto& old : std::as_const(previousDiscovery)) {
                // One unreachable address must not consume the whole budget.
                ReconnectBudget slice{ int(budget.remainingMs() / remaining--) };
                if (!slice.stopped() && !newComputer->queryEndpoint(nullptr, old, false, &slice))
                    m_Discovery.failedProbes.append(old);
            }
            newComputer->ipv6Address = m_Discovery.advertisedIpv6;
            if (QHostAddress(m_Address.address()).protocol() == QAbstractSocket::IPv4Protocol)
                newComputer->localAddress = m_Address;
        } else {
            newComputer->routes.add(m_Address);
        }

        QHostAddress hostAddress(m_Address.address());
        bool addressIsSiteLocalV4 =
                hostAddress.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
                hostAddress.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
                hostAddress.isInSubnet(QHostAddress("192.168.0.0"), 16);

        // Do network I/O before publishing the pointer. A new host can
        // otherwise be removed while the STUN query is still in progress.
        if ((m_Mdns || !known) && addressIsSiteLocalV4 && newComputer->remoteAddress.isNull() &&
            newComputer->getActiveAddressReachability() != NvComputer::RI_VPN) {
            quint32 addr;
            int err = LiFindExternalAddressIP4("stun.moonlight-stream.org", 3478, &addr);
            if (!err)
                newComputer->setRemoteAddress(QHostAddress(qFromBigEndian(addr)));
            else
                qWarning() << "STUN failed to get WAN address:" << err;
        }

        using Result = NvComputer::MergeResult;
        Result result = Result::Rejected;
        NvComputer* host;
        {
            QWriteLocker lock(&m_ComputerManager->m_Lock);
            host = m_ComputerManager->m_KnownHosts.value(newComputer->uuid);
            if (host) {
                result = host->mergeEndpoint(*newComputer, m_Mdns, m_Discovery);
                if (result == Result::Changed)
                    qInfo() << "Merged endpoint" << m_Address.toString()
                            << "without switching route";
            } else if (!known) {
                // Don't resurrect a host deleted during verification.
                if (m_Mdns)
                    newComputer->rememberDiscovery(m_Address, m_Discovery);
                host = newComputer.release();
                m_ComputerManager->m_KnownHosts.insert(host->uuid, host);
                m_ComputerManager->startPollingComputer(host);
                result = Result::Changed;
            }
        }
        if (!m_Mdns)
            emit computerAddCompleted(result != Result::Rejected, false);
        if (result == Result::Changed)
            emit computerStateChanged(host);
    }

    ComputerManager* m_ComputerManager;
    HostRoute::Discovery m_Discovery;
    NvAddress m_Address;
    bool m_Mdns;
    bool m_AboutToQuit;
};

void ComputerManager::addNewHost(NvAddress address, HostRoute::Discovery discovery, QObject* batch,
                                 int retryMs)
{
    // Punt to a worker thread to avoid stalling the
    // UI while waiting for serverinfo query to complete
    auto* addTask = new PendingAddTask(this, address, discovery);
    if (batch) {
        // Only a failed fetch schedules another attempt. Destroying the
        // batch cancels both queued notifications and pending timers.
        connect(
            addTask, &PendingAddTask::endpointUnavailable, batch,
            [this, batch, address, discovery, retryMs] {
                QTimer::singleShot(retryMs, batch, [this, batch, address, discovery, retryMs] {
                    addNewHost(address, discovery, batch, qMin(60000, retryMs * 2));
                });
            },
            Qt::QueuedConnection);
    }
    QThreadPool::globalInstance()->start(addTask);
}

QString ComputerManager::generatePinString()
{
    return QString::asprintf("%04u", QRandomGenerator::system()->bounded(10000));
}

#include "computermanager.moc"
