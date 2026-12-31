#pragma once

#include "easytierprotocol.h"
#include "nvaddress.h"
#include <QSslCertificate>
#include <functional>
#include <memory>

class NvHTTP;
namespace EasyTier {
constexpr int HttpsOffset = -5;
constexpr int UsbOffset = 7;
constexpr int VideoOffset = 9;
constexpr int ControlOffset = 10;
constexpr int AudioOffset = 11;
constexpr int MicOffset = 12;
constexpr int RtspOffset = 21;

struct Host
{
    QString uuid;
    QSslCertificate certificate;
};

enum class Status
{
    Saved,
    Approval,
    Rejected,
    Unavailable,
    Invalid,
    Identity,
    Storage,
    Revoked
};
struct EnrollmentResult
{
    Status status;
    QString approvalCode = {};
};

bool onLan(const NvAddress& address);
QJsonObject readRecord(const Host& host);
bool forget(const QString& uuid);

// Only a live invitation may request a new grant. LAN callers refresh an existing one.
struct Registration
{
    Invitation invitation;
    QByteArray proofKey;
    std::function<bool()> current;
};
EnrollmentResult syncEnrollment(const Host& host, NvHTTP& http, const QJsonObject& expectedRecord,
                                Registration* registration = nullptr);

struct Route
{
    // Only the loopback endpoint is used by the client. The advertised ports
    // belong to Sunshine and must never replace the local forwarding ports.
    NvAddress endpoint;
    quint16 remoteHttpPort = 0;
    quint16 remoteUsbPort = 0;
    quint16 localHttpsPort() const { return endpoint.port() + HttpsOffset; }
    quint16 localUsbPort() const { return endpoint.port() + UsbOffset; }
    quint16 remoteHttpsPort() const { return remoteHttpPort + HttpsOffset; }
    virtual bool running() const = 0;
    virtual ~Route() = default;
};
std::shared_ptr<Route> startInvitation(const Invitation& invitation, bool& portsInUse);
std::shared_ptr<Route> acquire(const Host& host, bool* portsInUse = nullptr);
std::shared_ptr<Route> current(const Host& host);
}
