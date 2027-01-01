#pragma once

#include "nvcomputer.h"
#include "settings/streamingpreferences.h"
#include "settings/compatfetcher.h"

#include <qmdnsengine/server.h>
#include <qmdnsengine/browser.h>

#include <QThread>
#include <QReadWriteLock>
#include <QSettings>
#include <QRunnable>
#include <QTimer>
#include <QMutex>
#include <QWaitCondition>

class ComputerManager;
class RemoteInvitation;
class StreamQualityProbe;
class MdnsServiceWatcher;

class DelayedFlushThread : public QThread
{
    Q_OBJECT

public:
    DelayedFlushThread(ComputerManager* cm)
        : m_ComputerManager(cm)
    {
        setObjectName("CM Delayed Flush Thread");
    }

    void run();

private:
    ComputerManager* m_ComputerManager;
};

class ComputerPollingEntry
{
public:
    ComputerPollingEntry()
        : m_ActiveThread(nullptr)
    {

    }

    virtual ~ComputerPollingEntry()
    {
        interrupt();

        // interrupt() should have taken care of this
        Q_ASSERT(m_ActiveThread == nullptr);

        for (QThread* thread : std::as_const(m_InactiveList)) {
            thread->wait();
            delete thread;
        }
    }

    bool isActive()
    {
        cleanInactiveList();

        return m_ActiveThread != nullptr;
    }

    void setActiveThread(QThread* thread)
    {
        cleanInactiveList();

        Q_ASSERT(!isActive());
        m_ActiveThread = thread;
    }

    void interrupt()
    {
        cleanInactiveList();

        if (m_ActiveThread != nullptr) {
            // Interrupt the active thread
            m_ActiveThread->requestInterruption();

            // Place it on the inactive list awaiting death
            m_InactiveList.append(m_ActiveThread);

            m_ActiveThread = nullptr;
        }
    }

private:
    void cleanInactiveList()
    {
        QMutableListIterator<QThread*> i(m_InactiveList);

        // Reap any threads that have finished
        while (i.hasNext()) {
            i.next();

            QThread* thread = i.value();
            if (thread->isFinished()) {
                delete thread;
                i.remove();
            }
        }
    }

    QThread* m_ActiveThread;
    QList<QThread*> m_InactiveList;
};

class ComputerManager : public QObject
{
    Q_OBJECT

    friend class DeferredHostDeletionTask;
    friend class PendingAddTask;
    friend class PendingPairingTask;
    friend class DelayedFlushThread;
    friend class RemoteInvitation;
    Q_PROPERTY(bool invitationsSupported READ invitationsSupported CONSTANT)

public:
    explicit ComputerManager(StreamingPreferences* prefs);

    virtual ~ComputerManager();

    Q_INVOKABLE QVariantMap directConnectionStatus(QString uuid);
    Q_INVOKABLE void retryDirectConnection(QString uuid);
    Q_INVOKABLE bool disableDirectConnection(QString uuid, QString generation);
    bool invitationsSupported() const;
    Q_INVOKABLE QString startInvitation(const QString& link, const QString& expectedUuid);
    Q_INVOKABLE void respondToInvitation(bool proceed);
    Q_INVOKABLE QVariantMap remoteOpenStatus(const QString& uuid);
    Q_INVOKABLE bool startQualityProbe(const QString& uuid);
    Q_INVOKABLE void cancelQualityProbe();
    Q_INVOKABLE bool qualityResultCurrent(const QString& uuid, const QString& token);
    Q_INVOKABLE void startPolling();

    Q_INVOKABLE void stopPollingAsync();

    Q_INVOKABLE void addNewHostManually(QString address);
    Q_INVOKABLE QObject* streamLockFor(const QString& uuid);
    Q_INVOKABLE QVariantMap hostAddressStatus(const QString& uuid);
    Q_INVOKABLE QString normalizeHostAddress(const QString& input) const;
    Q_INVOKABLE bool saveHostAddresses(const QString& uuid, quint32 revision,
                                       const QVariantList& manual, const QString& preferred);

    void addNewHost(NvAddress address, HostRoute::Discovery discovery = {},
                    QObject* batch = nullptr, int retryMs = 2000);

    QString generatePinString();

    void pairHost(NvComputer* computer, QString pin);

    void quitRunningApp(NvComputer* computer);

    QVector<NvComputer*> getComputers();

    // computer is deleted inside this call
    void deleteHost(NvComputer* computer);

    void renameHost(NvComputer* computer, QString name);

    void clientSideAttributeUpdated(NvComputer* computer);

signals:
    void computerStateChanged(NvComputer* computer);
    void hostAddressStatusChanged(const QString& uuid);

    void pairingCompleted(NvComputer* computer, QString error);
    void streamLockResetFailed(QString message);
    void invitationChanged(QString phase, QString detail);
    void qualityProgress(int received, int total);
    void qualityFinished(QString error, QVariantMap result);

    void computerAddCompleted(QVariant success, QVariant detectedPortBlocking);

    void quitAppCompleted(QVariant error);

private slots:
    void handleAboutToQuit();

    void handleComputerStateChanged(NvComputer* computer);

    void handleMdnsServiceResolved(QObject* batch, quint16 port,
                                   const QVector<QHostAddress>& addresses,
                                   const QVector<QHostAddress>& candidates);

private:
    QVector<NvComputer*> sortedComputersLocked() const;
    void saveHosts();

    void saveHost(NvComputer* computer);

    void startPollingComputer(NvComputer* computer);

#ifdef HAVE_EASYTIER
    RemoteInvitation* m_Invitation = nullptr;
    QString m_InvitingUuid;
#endif
    StreamingPreferences* m_Prefs;
    StreamQualityProbe* m_QualityProbe = nullptr;
    int m_PollingRef;
    QReadWriteLock m_Lock;
    QMap<QString, NvComputer*> m_KnownHosts;
    QMap<QString, ComputerPollingEntry*> m_PollEntries;
    QHash<QString, NvComputer> m_LastSerializedHosts; // Protected by m_DelayedFlushMutex
    QSharedPointer<QMdnsEngine::Server> m_MdnsServer;
    QMdnsEngine::Browser* m_MdnsBrowser;
    QHash<QByteArray, MdnsServiceWatcher*> m_MdnsServices;
    quint64 m_DiscoverySequence = 0;
    CompatFetcher m_CompatFetcher;
    DelayedFlushThread* m_DelayedFlushThread;
    QMutex m_DelayedFlushMutex; // Lock ordering: Must never be acquired while holding NvComputer lock
    QWaitCondition m_DelayedFlushCondition;
    bool m_NeedsDelayedFlush;
};
