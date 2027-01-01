#pragma once

#include <QObject>
#include <QByteArray>

// One instance per launch or management dialog. A successful verification
// only authorizes this launch, and only while the stored record is unchanged.
class StreamLock final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString hostName READ hostName CONSTANT)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
public:
    StreamLock(QString uuid, QString name, QObject* parent = nullptr);
    QString hostName() const { return m_Name; }
    bool busy() const { return m_Busy; }
    bool authorized() const;
    void inheritApproval(const StreamLock& source);
    static bool resetAfterPairing(const QString& uuid);
    static QString resetWarning();

    Q_INVOKABLE bool locked() const;
    Q_INVOKABLE void unlock(const QString& password);
    Q_INVOKABLE void updatePassword(const QString& current, const QString& replacement);
    Q_INVOKABLE void disable(const QString& current);

signals:
    void busyChanged();
    void finished(QString error);

private:
    enum class Action
    {
        Unlock,
        Save,
        Disable
    };
    void submit(Action action, const QString& current, const QString& replacement);
    const QString m_Key;
    const QString m_Name;
    QByteArray m_Approval;
    bool m_Busy = false;
};
