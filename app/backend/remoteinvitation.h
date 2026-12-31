#pragma once

#include "easytier.h"
#include "reconnectbudget.h"
#include <QThread>

class ComputerManager;
class NvComputer;

class RemoteInvitation final : public QThread
{
    Q_OBJECT

public:
    RemoteInvitation(ComputerManager* manager, EasyTier::Invitation invitation,
                     QSslCertificate prior);
    void cancel();
    void proceed() { m_Proceed.store(true); }
    bool cancelled() const { return m_Cancelled.load(); }
    QString result() const { return m_Result; } // Only after finished().

signals:
    void progress(QString phase, QString detail = {});

private:
    void run() override;
    QString connectHost();
    QString registerDevice(NvHTTP& http);
    bool savePairing(const NvComputer& verified, const QString& pairName);
    bool current() const;
    bool waitForUser(const QString& phase, const QString& name = {});

    ComputerManager* const m_Manager;
    EasyTier::Invitation m_Invitation;
    QSslCertificate m_Prior;
    ReconnectBudget m_Budget;
    std::atomic_bool m_Cancelled{ false }, m_Proceed{ false };
    std::shared_ptr<EasyTier::Route> m_Route;
    QString m_Result;
};
