#pragma once

#include <QJsonObject>
#include <QString>

namespace EasyTier {
struct Invitation
{
    QString uuid;
    qint64 expiresAt = 0;
    QJsonObject config;
};

enum class InviteError
{
    None,
    Invalid,
    Expired,
    Clock
};
InviteError parseInvitation(const QString& input, qint64 now, Invitation& invitation);
QJsonObject parseMessage(const QByteArray& bytes);
QByteArray hexField(const QJsonObject& object, const char* field);
QJsonObject enrollmentProof(const QJsonObject& fields, const QByteArray& secret);
bool validConfig(const QJsonObject& config);
bool matchesInvitation(const QJsonObject& config, const Invitation& invitation);
bool revoked(int status, const QJsonObject& body);
}
