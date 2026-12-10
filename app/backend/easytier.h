#pragma once

#include "nvaddress.h"
#include <QSslCertificate>
#include <QJsonObject>
#include <memory>

class NvHTTP;
namespace EasyTier {
struct Host
{
    QString uuid;
    QSslCertificate certificate;
};

struct EnrollmentResult
{
    QString approvalCode;
    bool completed = false;
    bool credentialStoreError = false;
};

bool onLan(const NvAddress& address);
bool beginEnrollment(const Host& host, bool freshPairing = true);
EnrollmentResult enrollPending(const Host& host, NvHTTP& http);
QJsonObject readRecord(const Host& host);
bool forget(const QString& uuid);

// The monitor and an active streaming session each hold a lease.
struct Route
{
    NvAddress endpoint;
    virtual ~Route() = default;
};
std::shared_ptr<Route> acquire(const Host& host, bool* portsInUse = nullptr);
std::shared_ptr<Route> current(const Host& host);
}
