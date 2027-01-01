#pragma once

#include "nvhttp.h"
#include "nvaddress.h"
#include "hostphysicaldisplaymode.h"

#include <memory>
#include <optional>
#include <QThread>
#include <QElapsedTimer>
#include <QHash>
#include <QReadWriteLock>
#include <QSettings>
#include <QRunnable>

namespace EasyTier {
struct Route;
}

class CopySafeReadWriteLock : public QReadWriteLock
{
public:
    CopySafeReadWriteLock() = default;

    // Don't actually copy the QReadWriteLock
    CopySafeReadWriteLock(const CopySafeReadWriteLock&) : QReadWriteLock() {}
    CopySafeReadWriteLock& operator=(const CopySafeReadWriteLock &) { return *this; }
};

class NvComputer
{
    friend class PcMonitorThread;
    friend class ComputerManager;
    friend class PendingQuitTask;

private:
    void sortAppList();

    bool updateAppList(QVector<NvApp> newAppList);

    bool pendingQuit;

public:
    NvComputer() = default;

    // Caller is responsible for synchronizing read access to the other host
    NvComputer(const NvComputer&) = default;

    // Caller is responsible for synchronizing read access to the other host
    NvComputer& operator=(const NvComputer &) = default;

    explicit NvComputer(NvHTTP& http, QString serverInfo);

    explicit NvComputer(QSettings& settings);

    void
    setRemoteAddress(QHostAddress);

    bool update(const NvComputer& that, bool updateEasyTierAddress = false);

    bool
    wake() const;

    enum ReachabilityType
    {
        RI_UNKNOWN,
        RI_LAN,
        RI_VPN,
    };

    ReachabilityType
    getActiveAddressReachability() const;

    QVector<NvAddress>
    uniqueAddresses() const;

    // Caller holds the host lock when building a consistent UI snapshot.
    QVector<NvAddress> addressesLocked() const;
    QVector<NvAddress> connectionOrder(bool measure) const;
    std::unique_ptr<NvComputer> queryEndpoint(QNetworkAccessManager* manager,
                                              const NvAddress& address, bool easyTier,
                                              const ReconnectBudget* budget = nullptr) const;

    void
    serialize(QSettings& settings, bool serializeApps) const;

    // Caller is responsible for synchronizing read access to both hosts
    bool
    isEqualSerialized(const NvComputer& that) const;

    enum PairState
    {
        PS_UNKNOWN,
        PS_PAIRED,
        PS_NOT_PAIRED
    };

    enum ComputerState
    {
        CS_UNKNOWN,
        CS_ONLINE,
        CS_OFFLINE
    };

    // Ephemeral traits
    ComputerState state;
    PairState pairState;
    bool canManageStreamLock() const
    {
        return !uuid.isEmpty() &&
               (pairState == PS_PAIRED || (pairState == PS_UNKNOWN && !serverCert.isNull()));
    }
    NvAddress activeAddress;
    quint32 addressRevision = 0;
    quint32 discoveryRevision = 0;
    quint64 pathRevision = 0;
    // An empty list is usable only after a successful fetch on this path.
    std::optional<quint64> appListRevision;
    bool appListReady() const { return !appList.isEmpty() || appListRevision == pathRevision; }
    bool foundationHost = false;
    QVariantMap quality;
    QByteArray qualityNetwork;
    QElapsedTimer qualityAge;
    std::weak_ptr<EasyTier::Route> qualityRoute;
    bool qualityAvailable() const
    {
        return state == CS_ONLINE && pairState == PS_PAIRED && !serverCert.isNull() &&
               !activeAddress.isNull() && activeHttpsPort &&
               (foundationHost || (directEnrolled && easyTierAddress == activeAddress));
    }
    bool qualityFresh() const
    {
        return qualityAvailable() && qualityAge.isValid() && qualityAge.elapsed() < 30 * 60 * 1000;
    }
    enum class MergeResult
    {
        Rejected,
        Unchanged,
        Changed
    };
    MergeResult mergeEndpoint(const NvComputer& incoming, bool mdns,
                              const HostRoute::Discovery& discovery = {});
    bool rememberDiscovery(const NvAddress& endpoint, const HostRoute::Discovery& discovery);
    quint64 verificationRevisionLocked() const { return m_VerificationRevision; }
    void clearDirectEnrollmentLocked();
    NvAddress easyTierAddress; // Temporary endpoint owned by the direct-route runtime.
    bool directEnrolled = false;
    bool directListFailed = false;
    bool directRevoked = false;
    bool directDiscoveryRefreshError = false;
    quint64 directEnrollmentGeneration = 0;
    bool directRetryRequested = false;
    bool directPortsInUse = false;
    bool directRetryWaiting = false;
    bool directConnecting = false; // A direct-route attempt is in progress
    int directFailures = 0;        // Consecutive direct-route attempts without success
    int directProbeFailures = 0;   // Only attempts with a running local core
    void recordDirectFailure(bool coreRunning)
    {
        ++directFailures;
        directProbeFailures = coreRunning ? directProbeFailures + 1 : 0;
    }
    void resetDirectFailures() { directFailures = directProbeFailures = 0; }
    uint16_t activeHttpsPort;
    int currentGameId;
    QString gfeVersion;
    QString appVersion;
    QVector<NvDisplayMode> displayModes;
    int maxLumaPixelsHEVC;
    int serverCodecModeSupport;
    bool supportsPhysicalDisplayMode = false;
    QString gpuModel;
    bool isSupportedServerVersion;

    // Persisted traits
    HostPhysicalDisplayMode physicalDisplayMode = HostPhysicalDisplayMode::FollowHost;
    NvAddress localAddress;
    NvAddress remoteAddress;
    NvAddress ipv6Address;
    HostAddresses routes;
    QByteArray macAddress;
    QString name;
    bool hasCustomName;
    QString uuid;
    QSslCertificate serverCert;
    QVector<NvApp> appList;
    bool isNvidiaServerSoftware;
    // Remember to update isEqualSerialized() when adding fields here!

    // Synchronization
    mutable CopySafeReadWriteLock lock;

    // Static methods for pairname management
    static void savePairname(const QString& uuid, const QString& pairname);
    static QString getPairname(const QString& uuid);

private:
    quint64 m_LastDiscoveryV4 = 0;
    quint64 m_LastDiscoveryV6 = 0;
    quint64 m_VerificationRevision = 0;
    QHash<QString, quint64> m_LastVerification;
    bool m_RetiredActiveAddress = false;
    bool updateLocked(const NvComputer& that, bool updateEasyTierAddress);
    uint16_t externalPort;
    QVector<NvAddress> m_TestedAddresses;
    mutable bool m_HasActiveAddressReachability = false;
    mutable NvAddress m_ActiveAddressReachabilityAddress;
    mutable ReachabilityType m_ActiveAddressReachability = RI_UNKNOWN;
};
