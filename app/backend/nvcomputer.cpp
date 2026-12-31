#include "nvcomputer.h"
#include "nvapp.h"
#ifdef HAVE_EASYTIER
#include "easytier.h"
#endif
#include "settings/compatfetcher.h"

#include <QUdpSocket>
#include <QHostInfo>
#include <QNetworkInterface>
#include <QNetworkProxy>

#define SER_NAME "hostname"
#define SER_UUID "uuid"
#define SER_MAC "mac"
#define SER_LOCALADDR "localaddress"
#define SER_LOCALPORT "localport"
#define SER_REMOTEADDR "remoteaddress"
#define SER_REMOTEPORT "remoteport"
#define SER_IPV6ADDR "ipv6address"
#define SER_IPV6PORT "ipv6port"
#define SER_APPLIST "apps"
#define SER_SRVCERT "srvcert"
#define SER_CUSTOMNAME "customname"
#define SER_PHYSICALDISPLAYMODE "physicaldisplaymode"
#define SER_NVIDIASOFTWARE "nvidiasw"

NvComputer::NvComputer(QSettings& settings)
{
    this->name = settings.value(SER_NAME).toString();
    this->uuid = settings.value(SER_UUID).toString();
    this->hasCustomName = settings.value(SER_CUSTOMNAME).toBool();
    this->physicalDisplayMode =
        hostPhysicalDisplayModeFromInt(settings.value(SER_PHYSICALDISPLAYMODE).toInt());
    this->macAddress = settings.value(SER_MAC).toByteArray();
    this->localAddress = NvAddress(settings.value(SER_LOCALADDR).toString(),
                                   settings.value(SER_LOCALPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->remoteAddress = NvAddress(settings.value(SER_REMOTEADDR).toString(),
                                    settings.value(SER_REMOTEPORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    this->ipv6Address = NvAddress(settings.value(SER_IPV6ADDR).toString(),
                                  settings.value(SER_IPV6PORT, QVariant(DEFAULT_HTTP_PORT)).toUInt());
    routes.load(settings);
    this->serverCert = QSslCertificate(settings.value(SER_SRVCERT).toByteArray());
    this->isNvidiaServerSoftware = settings.value(SER_NVIDIASOFTWARE).toBool();

    int appCount = settings.beginReadArray(SER_APPLIST);
    this->appList.reserve(appCount);
    for (int i = 0; i < appCount; i++) {
        settings.setArrayIndex(i);

        NvApp app(settings);
        this->appList.append(app);
    }
    settings.endArray();
    // sortAppList();

    this->currentGameId = 0;
    this->pairState = PS_UNKNOWN;
    this->state = CS_UNKNOWN;
    this->gfeVersion = nullptr;
    this->appVersion = nullptr;
    this->maxLumaPixelsHEVC = 0;
    this->serverCodecModeSupport = 0;
    this->pendingQuit = false;
    this->gpuModel = nullptr;
    this->isSupportedServerVersion = true;
    this->externalPort = this->remoteAddress.port();
    this->activeHttpsPort = 0;
}

void NvComputer::setRemoteAddress(QHostAddress address)
{
    QWriteLocker lock(&this->lock);

    Q_ASSERT(this->externalPort != 0);

    this->remoteAddress = NvAddress(address, this->externalPort);
}

void NvComputer::serialize(QSettings& settings, bool serializeApps) const
{
    QReadLocker lock(&this->lock);

    settings.setValue(SER_NAME, name);
    settings.setValue(SER_CUSTOMNAME, hasCustomName);
    settings.setValue(SER_PHYSICALDISPLAYMODE, static_cast<int>(physicalDisplayMode));
    settings.setValue(SER_UUID, uuid);
    settings.setValue(SER_MAC, macAddress);
    settings.setValue(SER_LOCALADDR, localAddress.address());
    settings.setValue(SER_LOCALPORT, localAddress.port());
    settings.setValue(SER_REMOTEADDR, remoteAddress.address());
    settings.setValue(SER_REMOTEPORT, remoteAddress.port());
    settings.setValue(SER_IPV6ADDR, ipv6Address.address());
    settings.setValue(SER_IPV6PORT, ipv6Address.port());
    routes.save(settings);
    settings.setValue(SER_SRVCERT, serverCert.toPem());
    settings.setValue(SER_NVIDIASOFTWARE, isNvidiaServerSoftware);

    // Avoid deleting an existing applist if we couldn't get one
    if (!appList.isEmpty() && serializeApps) {
        settings.remove(SER_APPLIST);
        settings.beginWriteArray(SER_APPLIST);
        for (int i = 0; i < appList.count(); i++) {
            settings.setArrayIndex(i);
            appList.at(i).serialize(settings);
        }
        settings.endArray();
    }
}

bool NvComputer::isEqualSerialized(const NvComputer &that) const
{
    return this->name == that.name && this->hasCustomName == that.hasCustomName &&
           this->physicalDisplayMode == that.physicalDisplayMode && this->uuid == that.uuid &&
           this->macAddress == that.macAddress && this->localAddress == that.localAddress &&
           this->remoteAddress == that.remoteAddress && this->ipv6Address == that.ipv6Address &&
           this->routes == that.routes && this->serverCert == that.serverCert &&
           this->isNvidiaServerSoftware == that.isNvidiaServerSoftware &&
           this->appList == that.appList;
}

void NvComputer::sortAppList()
{
    std::stable_sort(appList.begin(), appList.end(), [](const NvApp& app1, const NvApp& app2) {
       return app1.name.toLower() < app2.name.toLower();
    });
}

NvComputer::NvComputer(NvHTTP& http, QString serverInfo)
{
    this->serverCert = http.serverCert();

    this->hasCustomName = false;
    this->name = NvHTTP::getXmlString(serverInfo, "hostname");
    if (this->name.isEmpty()) {
        this->name = "UNKNOWN";
    }

    this->uuid = NvHTTP::getXmlString(serverInfo, "uniqueid");
    QString newMacString = NvHTTP::getXmlString(serverInfo, "mac");
    if (newMacString != "00:00:00:00:00:00") {
        QStringList macOctets = newMacString.split(':');
        for (const QString& macOctet : std::as_const(macOctets)) {
            this->macAddress.append((char) macOctet.toInt(nullptr, 16));
        }
    }

    this->supportsPhysicalDisplayMode = NvHTTP::supportsPhysicalDisplayMode(serverInfo);
    const auto sunshine = NvHTTP::getXmlString(serverInfo, "SunshineVersion");
    foundationHost = supportsPhysicalDisplayMode || sunshine.endsWith(QStringLiteral("杂鱼")) ||
                     sunshine.contains("Foundation", Qt::CaseInsensitive);
    QString codecSupport = NvHTTP::getXmlString(serverInfo, "ServerCodecModeSupport");
    if (!codecSupport.isEmpty()) {
        this->serverCodecModeSupport = codecSupport.toInt();
    }
    else {
        // Assume H.264 is always supported
        this->serverCodecModeSupport = SCM_H264;
    }

    QString maxLumaPixelsHEVC = NvHTTP::getXmlString(serverInfo, "MaxLumaPixelsHEVC");
    if (!maxLumaPixelsHEVC.isEmpty()) {
        this->maxLumaPixelsHEVC = maxLumaPixelsHEVC.toInt();
    }
    else {
        this->maxLumaPixelsHEVC = 0;
    }

    this->displayModes = NvHTTP::getDisplayModeList(serverInfo);
    std::stable_sort(this->displayModes.begin(), this->displayModes.end(),
                     [](const NvDisplayMode& mode1, const NvDisplayMode& mode2) {
        return (uint64_t)mode1.width * mode1.height * mode1.refreshRate <
                (uint64_t)mode2.width * mode2.height * mode2.refreshRate;
    });

    // We can get an IPv4 loopback address if we're using the GS IPv6 Forwarder
    this->localAddress = NvAddress(NvHTTP::getXmlString(serverInfo, "LocalIP"), http.httpPort());
    if (this->localAddress.address().startsWith("127.")) {
        this->localAddress = NvAddress();
    }

    QString httpsPort = NvHTTP::getXmlString(serverInfo, "HttpsPort");
    if (httpsPort.isEmpty() || (this->activeHttpsPort = httpsPort.toUShort()) == 0) {
        this->activeHttpsPort = DEFAULT_HTTPS_PORT;
    }

    // This is an extension which is not present in GFE. It is present for Sunshine to be able
    // to support dynamic HTTP WAN ports without requiring the user to manually enter the port.
    QString remotePortStr = NvHTTP::getXmlString(serverInfo, "ExternalPort");
    if (remotePortStr.isEmpty() || (this->externalPort = remotePortStr.toUShort()) == 0) {
        this->externalPort = http.httpPort();
    }

    QString remoteAddress = NvHTTP::getXmlString(serverInfo, "ExternalIP");
    if (!remoteAddress.isEmpty()) {
        this->remoteAddress = NvAddress(remoteAddress, this->externalPort);
    }
    else {
        this->remoteAddress = NvAddress();
    }

    // Real Nvidia host software (GeForce Experience and RTX Experience) both use the 'Mjolnir'
    // codename in the state field and no version of Sunshine does. We can use this to bypass
    // some assumptions about Nvidia hardware that don't apply to Sunshine hosts.
    this->isNvidiaServerSoftware = NvHTTP::getXmlString(serverInfo, "state").contains("MJOLNIR");

    this->pairState = NvHTTP::getXmlString(serverInfo, "PairStatus") == "1" ?
                PS_PAIRED : PS_NOT_PAIRED;
    this->currentGameId = NvHTTP::getCurrentGame(serverInfo);
    this->appVersion = NvHTTP::getXmlString(serverInfo, "appversion");
    this->gfeVersion = NvHTTP::getXmlString(serverInfo, "GfeVersion");
    this->gpuModel = NvHTTP::getXmlString(serverInfo, "gputype");
    this->activeAddress = http.address();
    if (!this->activeAddress.isNull()) {
        this->m_TestedAddresses.append(this->activeAddress);
    }
    this->state = NvComputer::CS_ONLINE;
    this->pendingQuit = false;
    this->isSupportedServerVersion = CompatFetcher::isGfeVersionSupported(this->gfeVersion);
}

bool NvComputer::wake() const
{
    QByteArray wolPayload;

    {
        QReadLocker readLocker(&lock);

        if (state == NvComputer::CS_ONLINE) {
            qWarning() << name << "is already online";
            return true;
        }

        if (macAddress.isEmpty()) {
            qWarning() << name << "has no MAC address stored";
            return false;
        }

        // Create the WoL payload
        wolPayload.append(QByteArray::fromHex("FFFFFFFFFFFF"));
        for (int i = 0; i < 16; i++) {
            wolPayload.append(macAddress);
        }
        Q_ASSERT(wolPayload.size() == 102);
    }

    // Ports used as-is
    const quint16 STATIC_WOL_PORTS[] = {
        9, // Standard WOL port (privileged port)
        47009, // Port opened by Moonlight Internet Hosting Tool for WoL (non-privileged port)
    };

    // Ports offset by the HTTP base port for hosts using alternate ports
    const quint16 DYNAMIC_WOL_PORTS[] = {
        47998, 47999, 48000, 48002, 48010, // Ports opened by GFE
    };

    // Add the addresses that we know this host to be
    // and broadcast addresses for this link just in
    // case the host has timed out in ARP entries.
    QMap<QString, QSet<quint16>> addressMap;
    QSet<quint16> basePortSet;
    const auto uniqueHostAddresses = uniqueAddresses();
    for (const NvAddress& addr : uniqueHostAddresses) {
        addressMap[addr.address()].insert(addr.port());
        basePortSet.insert(addr.port());
    }
    addressMap.insert("255.255.255.255", {});

    // Try to broadcast on all available NICs
    const auto allInterfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& nic : allInterfaces) {
        // Ensure the interface is up and skip the loopback adapter
        if ((nic.flags() & QNetworkInterface::IsUp) == 0 ||
                (nic.flags() & QNetworkInterface::IsLoopBack) != 0) {
            continue;
        }

        QHostAddress allNodesMulticast("FF02::1");
        const auto allInterfaceAddresses = nic.addressEntries();
        for (const QNetworkAddressEntry& addr : allInterfaceAddresses) {
            // Store the scope ID for this NIC if IPv6 is enabled
            if (!addr.ip().scopeId().isEmpty()) {
                allNodesMulticast.setScopeId(addr.ip().scopeId());
            }

            // Skip IPv6 which doesn't support broadcast
            if (!addr.broadcast().isNull()) {
                addressMap.insert(addr.broadcast().toString(), {});
            }
        }

        if (!allNodesMulticast.scopeId().isEmpty()) {
            addressMap.insert(allNodesMulticast.toString(), {});
        }
    }

    // Try all unique address strings or host names
    bool success = false;
    for (auto i = addressMap.constBegin(); i != addressMap.constEnd(); i++) {
        QHostAddress literalAddress;
        QList<QHostAddress> addressList;

        // If this is an IPv4/IPv6 literal, don't use QHostInfo::fromName() because that will
        // try to perform a reverse DNS lookup that leads to delays sending WoL packets.
        if (literalAddress.setAddress(i.key())) {
            addressList.append(literalAddress);
        }
        else {
            QHostInfo hostInfo = QHostInfo::fromName(i.key());
            if (hostInfo.error() != QHostInfo::NoError) {
                qWarning() << "Error resolving" << i.key() << ":" << hostInfo.errorString();
                continue;
            }

            addressList.append(hostInfo.addresses());
        }

        // Try all IP addresses that this string resolves to
        for (QHostAddress& address : addressList) {
            QUdpSocket sock;

            // Send to all static ports
            for (quint16 port : STATIC_WOL_PORTS) {
                if (sock.writeDatagram(wolPayload, address, port)) {
                    qInfo().nospace().noquote() << "Sent WoL packet to " << name << " via " << address.toString() << ":" << port;
                    success = true;
                }
                else {
                    qWarning() << "Send failed:" << sock.error();
                }
            }

            // One host name may have multiple manual port mappings. Broadcasts
            // use every known base port.
            const auto& basePorts = i.value().isEmpty() ? basePortSet : i.value();

            // Send to all dynamic ports using the HTTP port offset(s) for this address
            for (quint16 basePort : basePorts) {
                for (quint16 port : DYNAMIC_WOL_PORTS) {
                    port = (port - 47989) + basePort;

                    if (sock.writeDatagram(wolPayload, address, port)) {
                        qInfo().nospace().noquote() << "Sent WoL packet to " << name << " via " << address.toString() << ":" << port;
                        success = true;
                    }
                    else {
                        qWarning() << "Send failed:" << sock.error();
                    }
                }
            }
        }
    }

    return success;
}

NvComputer::ReachabilityType NvComputer::getActiveAddressReachability() const
{
    NvAddress copyOfActiveAddress;

    {
        QReadLocker readLocker(&lock);

        if (!easyTierAddress.isNull() && activeAddress == easyTierAddress)
            return RI_VPN;
        if (activeAddress.isNull()) {
            return ReachabilityType::RI_UNKNOWN;
        }

        if (m_HasActiveAddressReachability &&
                m_ActiveAddressReachabilityAddress == activeAddress) {
            return m_ActiveAddressReachability;
        }

        // Grab a copy of the active address to avoid having to hold
        // the computer lock while doing socket operations
        copyOfActiveAddress = activeAddress;
    }

    auto cacheResult = [this, &copyOfActiveAddress](ReachabilityType result) {
        QWriteLocker writeLocker(&lock);
        if (activeAddress == copyOfActiveAddress) {
            m_ActiveAddressReachabilityAddress = copyOfActiveAddress;
            m_ActiveAddressReachability = result;
            m_HasActiveAddressReachability = true;
        }
        return result;
    };

    QTcpSocket s;
    s.setProxy(QNetworkProxy::NoProxy);
    s.connectToHost(copyOfActiveAddress.address(), copyOfActiveAddress.port());
    if (s.waitForConnected(3000)) {
        Q_ASSERT(!s.localAddress().isNull());
        Q_ASSERT(!s.peerAddress().isNull());

        const auto allInterfaces = QNetworkInterface::allInterfaces();
        for (const QNetworkInterface& nic : allInterfaces) {
            // Ensure the interface is up
            if ((nic.flags() & QNetworkInterface::IsUp) == 0) {
                continue;
            }

            const auto allInterfaceAddresses = nic.addressEntries();
            for (const QNetworkAddressEntry& addr : allInterfaceAddresses) {
                if (addr.ip() == s.localAddress()) {
                    qInfo() << "Found matching interface:" << nic.humanReadableName() << nic.hardwareAddress() << nic.flags();

#if QT_VERSION >= QT_VERSION_CHECK(5, 11, 0)
                    qInfo() << "Interface Type:" << nic.type();
                    qInfo() << "Interface MTU:" << nic.maximumTransmissionUnit();

                    if (nic.type() == QNetworkInterface::Virtual ||
                            nic.type() == QNetworkInterface::Ppp) {
                        // Treat PPP and virtual interfaces as likely VPNs
                        return cacheResult(ReachabilityType::RI_VPN);
                    }

                    if (nic.maximumTransmissionUnit() != 0 && nic.maximumTransmissionUnit() < 1500) {
                        // Treat MTUs under 1500 as likely VPNs
                        return cacheResult(ReachabilityType::RI_VPN);
                    }
#endif

                    if (nic.flags() & QNetworkInterface::IsPointToPoint) {
                        // Treat point-to-point links as likely VPNs.
                        // This check detects OpenVPN on Unix-like OSes.
                        return cacheResult(ReachabilityType::RI_VPN);
                    }

#ifdef Q_OS_WINDOWS
                    if (nic.name().startsWith("iftype53_") || nic.name().startsWith("iftype131_")) {
                        // Match by NDIS interface type. These values are Microsoft's recommended values for VPN connections:
                        // https://learn.microsoft.com/en-US/troubleshoot/windows-client/networking/windows-connection-manager-disconnects-wlan#more-information
                        //
                        // The following VPNs use IF_TYPE_PROP_VIRTUAL under Windows:
                        //  - WireguardNT VPNs
                        //  - All WinTun-based VPNs (such as Slack Nebula)
                        //  - OpenVPN with tap-windows6
                        return cacheResult(ReachabilityType::RI_VPN);
                    }
#endif

                    if (nic.hardwareAddress().startsWith("00:FF", Qt::CaseInsensitive)) {
                        // OpenVPN TAP interfaces have a MAC address starting with 00:FF on Windows
                        return cacheResult(ReachabilityType::RI_VPN);
                    }

                    if (nic.humanReadableName().startsWith("ZeroTier")) {
                        // ZeroTier interfaces always start with "ZeroTier"
                        return cacheResult(ReachabilityType::RI_VPN);
                    }

                    if (nic.humanReadableName().contains("VPN")) {
                        // This one is just a final VPN heuristic if all else fails
                        return cacheResult(ReachabilityType::RI_VPN);
                    }

                    // Didn't meet any of our VPN heuristics. Let's see if the peer address is on-link.
                    Q_ASSERT(addr.prefixLength() >= 0);
                    if (addr.prefixLength() >= 0 && s.localAddress().isInSubnet(s.peerAddress(), addr.prefixLength())) {
                        return cacheResult(ReachabilityType::RI_LAN);
                    }

                    // Default to unknown if nothing else matched
                    return cacheResult(ReachabilityType::RI_UNKNOWN);
                }
            }
        }

        qWarning() << "No match found for address:" << s.localAddress();
        return cacheResult(ReachabilityType::RI_UNKNOWN);
    }
    else {
        // If we fail to connect, just pretend that it's not a VPN
        qWarning() << "Unable to check for reachability within 3 seconds";
        return cacheResult(ReachabilityType::RI_UNKNOWN);
    }
}

bool NvComputer::updateAppList(QVector<NvApp> newAppList) {
    if (appList == newAppList) {
        return false;
    }

    // Propagate client-side attributes to the new app list
    for (const NvApp& existingApp : std::as_const(appList)) {
        for (NvApp& newApp : newAppList) {
            if (existingApp.id == newApp.id) {
                newApp.hidden = existingApp.hidden;
                newApp.directLaunch = existingApp.directLaunch;
            }
        }
    }

    appList = newAppList;
    // Preserve the order returned by the server. Client-side alphabetical
    // sorting was causing the displayed app list to differ from the
    // server-provided ordering.
    // If alphabetical sorting is desired later, call sortAppList() explicitly.
    return true;
}

QVector<NvAddress> NvComputer::uniqueAddresses() const
{
    QReadLocker readLocker(&lock);
    return addressesLocked();
}

// Polling and launch must validate the same identity and use the same
// forwarded HTTPS port. No host lock is held over network I/O.
std::unique_ptr<NvComputer> NvComputer::queryEndpoint(QNetworkAccessManager* manager,
                                                      const NvAddress& address, bool easyTier,
                                                      const ReconnectBudget* budget) const
{
    QReadLocker guard(&lock);
    NvHTTP http(address, easyTier ? address.port() - 5 : 0, serverCert, !isNvidiaServerSoftware,
                manager, uuid);
    guard.unlock();
    http.setReconnectBudget(budget);
    try {
        const auto info = easyTier ? http.getPairedServerInfo(NvHTTP::NVLL_NONE, 2000)
                                   : http.getServerInfo(NvHTTP::NVLL_NONE, true);
        auto response = std::make_unique<NvComputer>(http, info);
        if (response->uuid.isEmpty() || response->uuid != uuid)
            return {};
        if (easyTier) {
            if (response->pairState != PS_PAIRED)
                return {};
            response->localAddress = response->remoteAddress = response->ipv6Address = {};
            response->activeHttpsPort = http.httpsPort();
            response->easyTierAddress = address;
        }
        return response;
    } catch (const GfeHttpResponseException& e) {
        qWarning() << "Route rejected" << address.toString() << e.getStatusCode();
    } catch (const QtNetworkReplyException&) {
        // An unreachable address is expected during fallback.
    }
    return {};
}

void NvComputer::clearDirectEnrollmentLocked()
{
    ++directEnrollmentGeneration;
    ++discoveryRevision;
    directEnrolled = directRevoked = directDiscoveryRefreshError = false;
    directRetryRequested = directRetryWaiting = directPortsInUse = false;
    directConnecting = directListFailed = false;
    resetDirectFailures();
    qualityAge.invalidate();
    if (!easyTierAddress.isNull() && activeAddress == easyTierAddress) {
        ++pathRevision;
        activeAddress = {};
        activeHttpsPort = 0;
        state = CS_UNKNOWN;
    }
    easyTierAddress = {};
}

QVector<NvAddress> NvComputer::connectionOrder(bool measure) const
{
    QReadLocker guard(&lock);
    auto candidates = addressesLocked();
    const auto preferred = routes.preferred;
    const auto active = state == CS_ONLINE && !m_RetiredActiveAddress ? activeAddress : NvAddress();
    guard.unlock();
    if (measure)
        return HostRoute::measure(candidates, preferred, active);
    if (!active.isNull() && candidates.removeOne(active))
        candidates.prepend(active);
    if (!preferred.isNull() && candidates.removeOne(preferred))
        candidates.prepend(preferred);
    return candidates;
}

QVector<NvAddress> NvComputer::addressesLocked() const
{
    bool prioritizeLan = false;
#ifdef HAVE_EASYTIER
    prioritizeLan = EasyTier::onLan(localAddress);
#endif
    const bool skipActive = activeAddress == easyTierAddress || m_RetiredActiveAddress;
    return routes.candidates(skipActive ? NvAddress() : activeAddress, localAddress, remoteAddress,
                             ipv6Address, prioritizeLan);
}

// The host is either unpublished or locked for writing. Completions may arrive
// out of order because each address runs its own serverinfo and STUN requests.
bool NvComputer::rememberDiscovery(const NvAddress& endpoint, const HostRoute::Discovery& discovery)
{
    const QHostAddress ip(endpoint.address());
    auto lastSequence = [this](const QHostAddress& address) -> quint64& {
        return address.protocol() == QAbstractSocket::IPv6Protocol ? m_LastDiscoveryV6
                                                                   : m_LastDiscoveryV4;
    };
    auto& sequence = lastSequence(ip);
    if (ip.isNull() || !endpoint.port() || discovery.sequence < sequence)
        return false;
    sequence = discovery.sequence;
    const bool discoveredLocal = routes.discovered.contains(localAddress);
    const bool discoveredIpv6 = routes.discovered.contains(ipv6Address);
    const bool discoveredActive = routes.discovered.contains(activeAddress);
    // At capacity, probes can include the other family. A newer discovery
    // in that family supersedes its failures, even if this endpoint is current.
    QVector<NvAddress> currentFailures;
    for (const auto& old : discovery.failedProbes) {
        if (discovery.sequence >= lastSequence(QHostAddress(old.address())) &&
            m_LastVerification.value(old.toString()) <= discovery.probeSnapshot)
            currentFailures.append(old);
    }
    routes.remember(endpoint, currentFailures);
    for (const auto& old : std::as_const(currentFailures)) {
        if (!routes.discovered.contains(old))
            m_LastVerification.remove(old.toString());
    }
    // Siblings share a batch sequence. Even an unchanged route has been
    // reverified since other tasks took their snapshots.
    if (routes.discovered.contains(endpoint))
        m_LastVerification.insert(endpoint.toString(), ++m_VerificationRevision);
    if (discoveredLocal && !routes.discovered.contains(localAddress))
        localAddress = ip.protocol() == QAbstractSocket::IPv4Protocol ? endpoint : NvAddress();
    if (discoveredIpv6 && !routes.discovered.contains(ipv6Address))
        ipv6Address = ip.protocol() == QAbstractSocket::IPv6Protocol ? endpoint : NvAddress();
    if (discoveredActive && !routes.discovered.contains(activeAddress) && state == CS_OFFLINE)
        m_RetiredActiveAddress = true;
    return true;
}

// Discovery and manual additions contribute candidates only. The monitor
// owns the active endpoint, HTTPS port and EasyTier marker as one unit.
NvComputer::MergeResult NvComputer::mergeEndpoint(const NvComputer& incoming, bool mdns,
                                                  const HostRoute::Discovery& discovery)
{
    QWriteLocker guard(&lock);
    if (uuid.isEmpty() || uuid != incoming.uuid || serverCert != incoming.serverCert)
        return MergeResult::Rejected;
    if (mdns) {
        // A separate task may have won the race to publish this host.
        // Merge WAN hints without promoting them to verified endpoints.
        auto refresh = [](NvAddress& current, const NvAddress& hint) {
            if (hint.isNull() || hint == current)
                return false;
            current = hint;
            return true;
        };
        const auto previous = routes.discovered;
        if (!rememberDiscovery(incoming.activeAddress, discovery))
            return MergeResult::Unchanged;
        bool changed = previous != routes.discovered;
        if (discovery.sequence >= qMax(m_LastDiscoveryV4, m_LastDiscoveryV6)) {
            changed |= refresh(remoteAddress, incoming.remoteAddress);
            changed |= refresh(ipv6Address, incoming.ipv6Address);
        }
        if (!changed)
            return MergeResult::Unchanged;
        ++discoveryRevision;
    } else {
        if (!routes.add(incoming.activeAddress))
            return MergeResult::Unchanged;
        ++addressRevision;
    }
    return MergeResult::Changed;
}

bool NvComputer::update(const NvComputer& that, bool updateEasyTierAddress)
{
    // Lock us for write and them for read
    QWriteLocker thisLock(&this->lock);
    QReadLocker thatLock(&that.lock);
    return updateLocked(that, updateEasyTierAddress);
}

bool NvComputer::updateLocked(const NvComputer& that, bool updateEasyTierAddress)
{
    bool changed = false;

    // UUID may not change or we're talking to a new PC
    if (uuid.isEmpty() || uuid != that.uuid)
        return false;

    if (activeAddress != that.activeAddress || activeHttpsPort != that.activeHttpsPort ||
        serverCert != that.serverCert || pairState != that.pairState ||
        (updateEasyTierAddress && easyTierAddress != that.easyTierAddress)) {
        ++pathRevision;
        qualityAge.invalidate();
    }

#define ASSIGN_IF_CHANGED(field)       \
    if (this->field != that.field) {   \
        this->field = that.field;      \
        changed = true;                \
    }

#define ASSIGN_IF_CHANGED_AND_NONEMPTY(field) \
    if (!that.field.isEmpty() &&              \
        this->field != that.field) {          \
        this->field = that.field;             \
        changed = true;                       \
    }

#define ASSIGN_IF_CHANGED_AND_NONNULL(field)  \
    if (!that.field.isNull() &&               \
        this->field != that.field) {          \
        this->field = that.field;             \
        changed = true;                       \
    }

    if (!hasCustomName) {
        // Only overwrite the name if it's not custom
        ASSIGN_IF_CHANGED(name);
    }
    ASSIGN_IF_CHANGED_AND_NONEMPTY(macAddress);
    ASSIGN_IF_CHANGED_AND_NONNULL(localAddress);
    ASSIGN_IF_CHANGED_AND_NONNULL(remoteAddress);
    ASSIGN_IF_CHANGED_AND_NONNULL(ipv6Address);
    for (const auto& entry : that.routes.manual) {
        if (routes.add(entry.first, entry.second)) {
            ++addressRevision;
            changed = true;
        }
    }
    m_RetiredActiveAddress = false;
    ASSIGN_IF_CHANGED(activeHttpsPort);
    ASSIGN_IF_CHANGED(externalPort);
    ASSIGN_IF_CHANGED(pairState);
    ASSIGN_IF_CHANGED(serverCodecModeSupport);
    ASSIGN_IF_CHANGED(supportsPhysicalDisplayMode);
    ASSIGN_IF_CHANGED(foundationHost);
    ASSIGN_IF_CHANGED(currentGameId);
    if (updateEasyTierAddress) {
        ASSIGN_IF_CHANGED(easyTierAddress);
    }
    if (this->activeAddress != that.activeAddress) {
        this->activeAddress = that.activeAddress;
        this->m_HasActiveAddressReachability = false;
        this->m_ActiveAddressReachabilityAddress = NvAddress();
        this->m_ActiveAddressReachability = RI_UNKNOWN;
        changed = true;
    }
    ASSIGN_IF_CHANGED(state);
    ASSIGN_IF_CHANGED(gfeVersion);
    ASSIGN_IF_CHANGED(appVersion);
    ASSIGN_IF_CHANGED(isSupportedServerVersion);
    ASSIGN_IF_CHANGED(isNvidiaServerSoftware);
    ASSIGN_IF_CHANGED(maxLumaPixelsHEVC);
    ASSIGN_IF_CHANGED(gpuModel);
    ASSIGN_IF_CHANGED_AND_NONNULL(serverCert);
    ASSIGN_IF_CHANGED_AND_NONEMPTY(displayModes);

    if (!that.appList.isEmpty()) {
        // updateAppList() handles merging client-side attributes
        updateAppList(that.appList);
    }

    if (!this->activeAddress.isNull()) {
        bool activeAddressAlreadyTested = false;
        for (const NvAddress& testedAddress : std::as_const(m_TestedAddresses)) {
            if (testedAddress == this->activeAddress) {
                activeAddressAlreadyTested = true;
                break;
            }
        }

        if (!activeAddressAlreadyTested) {
            m_TestedAddresses.append(this->activeAddress);
        }
    }

    return changed;
}

void NvComputer::savePairname(const QString& uuid, const QString& pairname)
{
    QSettings settings;
    settings.beginGroup("Pairnames");
    settings.setValue(uuid, pairname);
    settings.endGroup();
}

QString NvComputer::getPairname(const QString& uuid)
{
    QSettings settings;
    settings.beginGroup("Pairnames");
    QString pairname = settings.value(uuid).toString();
    settings.endGroup();
    return pairname;
}
