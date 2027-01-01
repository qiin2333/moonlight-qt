#include "remoteinvitation.h"
#include "streamlock.h"
#include "computermanager.h"
#include "nvpairingmanager.h"

#include <QDateTime>
#include <QElapsedTimer>

RemoteInvitation::RemoteInvitation(ComputerManager* manager, EasyTier::Invitation invitation,
                                   QSslCertificate prior)
    : QThread(manager), m_Manager(manager), m_Invitation(std::move(invitation)),
      m_Prior(std::move(prior)),
      m_Budget(
          int(qMax<qint64>(0, m_Invitation.expiresAt * 1000 - QDateTime::currentMSecsSinceEpoch())))
{
}

void RemoteInvitation::cancel()
{
    m_Cancelled.store(true);
    m_Budget.cancel();
}

bool RemoteInvitation::current() const
{
    return !m_Budget.stopped() && m_Route && m_Route->running() &&
           QDateTime::currentSecsSinceEpoch() < m_Invitation.expiresAt;
}

bool RemoteInvitation::waitForUser(const QString& phase, const QString& name)
{
    m_Proceed.store(false);
    emit progress(phase, name);
    while (current()) {
        if (m_Proceed.exchange(false))
            return true;
        msleep(100);
    }
    return false;
}

void RemoteInvitation::run()
{
    try {
        m_Result = connectHost();
    } catch (const QtNetworkReplyException& error) {
        m_Result =
            error.getError() == QNetworkReply::SslHandshakeFailedError ? "identity" : "failed";
    } catch (const GfeHttpResponseException& error) {
        m_Result = error.getStatusCode() == 409 ? "identity" : "failed";
    } catch (const std::exception&) {
        m_Result = "failed";
    }
    if (m_Result != "saved" && (m_Budget.remainingMs() == 0 ||
                                QDateTime::currentSecsSinceEpoch() >= m_Invitation.expiresAt))
        m_Result = "expired";
    // Release the temporary instance before the monitor can use the grant.
    m_Route.reset();
    m_Invitation.config = {};
}

QString RemoteInvitation::connectHost()
{
    bool busy = false;
    m_Route = EasyTier::startInvitation(m_Invitation, busy);
    if (!m_Route)
        return busy ? "noPorts" : "unsupported";

    const auto address = m_Route->endpoint;
    NvHTTP http(address, m_Route->localHttpsPort(), m_Prior, true, nullptr, m_Invitation.uuid);
    http.setReconnectBudget(&m_Budget);
    auto readInfo = [&] {
        const auto xml = http.getServerInfo(NvHTTP::NVLL_NONE, true);
        // Unpaired serverinfo learns Sunshine's HTTPS port, not our listener.
        http.setHttpsPort(m_Route->localHttpsPort());
        return xml;
    };
    QElapsedTimer attempt;
    attempt.start();
    QString info;
    // An open local listener alone says nothing about the peer behind it.
    while (current() && attempt.elapsed() < 65000) {
        try {
            info = readInfo();
            break;
        } catch (const QtNetworkReplyException& error) {
            if (error.getError() == QNetworkReply::SslHandshakeFailedError)
                throw;
            msleep(300);
        }
    }
    if (info.isEmpty() || !current())
        return "failed";
    auto matches = [&](const QString& xml) {
        return NvHTTP::getXmlString(xml, "uniqueid") == m_Invitation.uuid &&
               NvHTTP::getXmlString(xml, "HttpsPort").toUShort() == m_Route->remoteHttpsPort();
    };
    if (!matches(info))
        return "identity";
    const auto pairStatus = NvHTTP::getXmlString(info, "PairStatus");
    if (!m_Prior.isNull() && pairStatus != "0" && pairStatus != "1")
        return "identity";
    const bool needsPin = m_Prior.isNull() || pairStatus == "0";
    const QString name = NvHTTP::getXmlString(info, "hostname").simplified().left(128);
    if (!waitForUser(needsPin ? "confirmPair" : "confirm",
                     name.isEmpty() ? m_Invitation.uuid : name))
        return "failed";

    if (needsPin) {
        const auto latest = readInfo();
        if (!matches(latest) ||
            (!m_Prior.isNull() && NvHTTP::getXmlString(latest, "PairStatus") != "0"))
            return "identity";
        NvComputer candidate(http, latest);
        candidate.activeHttpsPort = m_Route->localHttpsPort();
        if (!current() || candidate.appVersion.isEmpty())
            return "failed";
        NvPairingManager pairing(&candidate, &m_Budget);
        const auto pin = m_Manager->generatePinString();
        emit progress("pin", pin);
        // The first pairing request waits for the user with no HTTP timeout.
        QTimer monitor;
        connect(&monitor, &QTimer::timeout, &monitor, [this] {
            if (!current())
                m_Budget.cancel();
        });
        monitor.start(1000);
        QSslCertificate certificate;
        const auto result = pairing.pair(candidate.appVersion, pin, certificate);
        monitor.stop();
        if (result == NvPairingManager::PIN_WRONG)
            return "pinWrong";
        if (result == NvPairingManager::CERTIFICATE_CHANGED)
            return "identity";
        if (result != NvPairingManager::PAIRED || !current())
            return "failed";
        http.setServerCert(certificate);
        const auto verified = http.getPairedServerInfo(NvHTTP::NVLL_NONE, 5000);
        if (!matches(verified) || NvHTTP::getXmlString(verified, "PairStatus") != "1" ||
            !savePairing(NvComputer(http, verified), pairing.pairName()))
            return "identity";
    }
    return registerDevice(http);
}

bool RemoteInvitation::savePairing(const NvComputer& verified, const QString& pairName)
{
    if (!current())
        return false;
    {
        QWriteLocker lock(&m_Manager->m_Lock);
        if (cancelled())
            return false;
        auto* host = m_Manager->m_KnownHosts.value(verified.uuid);
        if (host) {
            QWriteLocker hostLock(&host->lock);
            if (host->serverCert != m_Prior)
                return false;
            host->serverCert = verified.serverCert;
            host->pairState = NvComputer::PS_PAIRED;
        } else {
            if (!m_Prior.isNull())
                return false;
            host = new NvComputer(verified);
            host->localAddress = host->remoteAddress = host->ipv6Address = host->activeAddress = {};
            host->activeHttpsPort = 0;
            host->state = NvComputer::CS_OFFLINE;
            m_Manager->m_KnownHosts.insert(host->uuid, host);
        }
    }
    if (!StreamLock::resetAfterPairing(verified.uuid))
        qWarning() << "Could not reset local stream lock after remote pairing";
    if (!pairName.isEmpty())
        NvComputer::savePairname(verified.uuid, pairName);
    m_Manager->saveHosts();
    return true;
}

QString RemoteInvitation::registerDevice(NvHTTP& http)
{
    using namespace EasyTier;
    const Host host{ m_Invitation.uuid, http.serverCert() };
    const auto expected = readRecord(host);
    Registration request{ m_Invitation, {}, m_Cancelled, [&] {
                             if (!current())
                                 return false;
                             QReadLocker lock(&m_Manager->m_Lock);
                             auto* saved = m_Manager->m_KnownHosts.value(host.uuid);
                             if (!saved)
                                 return false;
                             QReadLocker hostLock(&saved->lock);
                             return saved->serverCert == host.certificate;
                         } };
    QString lastCode;
    emit progress("registering");
    while (current()) {
        try {
            auto result = syncEnrollment(host, http, expected, &request);
            switch (result.status) {
            case Status::Saved:
                return "saved";
            case Status::Approval:
                if (lastCode != result.approvalCode) {
                    lastCode = result.approvalCode;
                    emit progress("approval", lastCode);
                }
                for (int i = 0; i < 50 && current(); ++i)
                    msleep(100);
                continue;
            case Status::Identity:
                return "identity";
            case Status::Storage:
                return "storage";
            case Status::Unavailable:
                break;
            default:
                return "rejected";
            }
        } catch (const QtNetworkReplyException& error) {
            if (error.getError() == QNetworkReply::SslHandshakeFailedError)
                return "identity";
        } catch (const GfeHttpResponseException&) {
            return "rejected";
        }
        if (!current() || !waitForUser("retryRegistration"))
            break;
        lastCode.clear();
        emit progress("registering");
    }
    return "rejected";
}
