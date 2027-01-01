#pragma once

#include <QKeySequence>
#include <QObject>
#include <QPointer>
#include <QVariantMap>
#include <QWindow>

class ShortcutStore : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap labels READ labels NOTIFY bindingsChanged)
    Q_PROPERTY(QVariantMap sequences READ sequences NOTIFY bindingsChanged)
    Q_PROPERTY(QVariantMap modified READ modified NOTIFY bindingsChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY bindingsChanged)
public:
    using HostSequence = QKeySequence (*)(Qt::Key);
    ShortcutStore(const QVariantList& streamRows, HostSequence hostSequence,
                  QObject* parent = nullptr);
    QVariantMap labels() const;
    QVariantMap sequences() const;
    QVariantMap modified() const;
    bool canUndo() const { return m_CanUndo; }

    Q_INVOKABLE QString text(const QString& action) const;
    Q_INVOKABLE QString defaultText(const QString& action) const;
    Q_INVOKABLE bool canClear(const QString& action) const;
    Q_INVOKABLE QString title(const QString& action) const;
    Q_INVOKABLE QString hostConflict(int key) const;
    Q_INVOKABLE QVariantMap preview(const QString& action, const QString& value) const;
    Q_INVOKABLE QString apply(const QString& action, const QString& value, const QString& mode);
    Q_INVOKABLE QString resetAll();
    Q_INVOKABLE QString undo();
    Q_INVOKABLE QVariantMap compose(const QString& key, int physicalModifiers) const;
    Q_INVOKABLE void beginCapture();
    Q_INVOKABLE void endCapture();

Q_SIGNALS:
    void bindingsChanged();
    void recordingText(QString label);
    void captured(QString value, QString label, QString error);

protected:
    bool eventFilter(QObject* target, QEvent* event) override;

private:
    using Overrides = QMap<QString, QString>;
    using Keys = QList<QKeySequence>;
    struct Plan
    {
        Overrides next;
        QString error;
        QString conflict;
        bool swap = false;
        bool replace = false;
    };
    Keys keys(const QString& action, const Overrides& values) const;
    QString validate(const QString& action, const QString& value) const;
    bool valid(const Overrides& values) const;
    Plan plan(const QString& action, const QString& value) const;
    QString commit(const Overrides& values, bool allowUndo = true);
    void publish();

    HostSequence m_HostSequence;
    QMap<QString, Keys> m_Defaults;
    QMap<QString, QString> m_Titles;
    Overrides m_Values;
    Overrides m_Previous;
    QByteArray m_Raw;
    bool m_CanUndo = false;
    QPointer<QWindow> m_Window;
    int m_HeldKey = 0;
    QKeySequence m_Pending;
};
