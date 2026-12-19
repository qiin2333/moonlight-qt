#include "../../app/backend/statusnotifierhost.h"

#include <QCoreApplication>
#include <QDBusConnectionInterface>
#include <QDBusVirtualObject>
#include <QDebug>
#include <QProcess>

class FakeWatcher : public QDBusVirtualObject
{
public:
    explicit FakeWatcher(const QString& mode) : m_Mode(mode) {}

    QString introspect(const QString&) const override { return QString(); }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection& connection) override
    {
        if (message.interface() != QStringLiteral("org.freedesktop.DBus.Properties") ||
            message.member() != QStringLiteral("Get") ||
            message.arguments() !=
                QVariantList{ QStringLiteral("org.kde.StatusNotifierWatcher"),
                              QStringLiteral("IsStatusNotifierHostRegistered") }) {
            return false;
        }

        if (m_Mode == QStringLiteral("timeout")) {
            return true;
        }
        if (m_Mode == QStringLiteral("error")) {
            return connection.send(message.createErrorReply(QDBusError::UnknownProperty,
                                                            QStringLiteral("Missing property")));
        }

        const QVariant value = m_Mode == QStringLiteral("wrong-type")
                                   ? QVariant(QStringLiteral("true"))
                                   : QVariant(m_Mode == QStringLiteral("registered"));
        return connection.send(message.createReply(QVariant::fromValue(QDBusVariant(value))));
    }

private:
    QString m_Mode;
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QString service = QStringLiteral("org.kde.StatusNotifierWatcher");
    auto bus = QDBusConnection::sessionBus();

    if (app.arguments().size() == 2) {
        FakeWatcher watcher(app.arguments().at(1));
        if (!bus.registerVirtualObject(QStringLiteral("/StatusNotifierWatcher"), &watcher) ||
            !bus.registerService(service)) {
            return 1;
        }
        qInfo("ready");
        return app.exec();
    }

    // Run only on a private session bus (dbus-run-session).
    if (!bus.isConnected() || !bus.interface() ||
        bus.interface()->isServiceRegistered(service).value()) {
        qCritical("Test requires an isolated D-Bus session with no existing watcher");
        return 1;
    }
    if (isStatusNotifierHostRegistered()) {
        qCritical("Absent watcher was reported available");
        return 1;
    }

    const QStringList modes{ QStringLiteral("unregistered"), QStringLiteral("registered"),
                             QStringLiteral("wrong-type"), QStringLiteral("error"),
                             QStringLiteral("timeout") };
    for (const QString& mode : modes) {
        QProcess watcher;
        watcher.setProcessChannelMode(QProcess::MergedChannels);
        watcher.start(app.applicationFilePath(), { mode });
        if (!watcher.waitForStarted() || !watcher.waitForReadyRead(5000) ||
            !watcher.readAll().contains("ready")) {
            qCritical() << "Watcher failed to start:" << mode;
            return 1;
        }
        const bool available = isStatusNotifierHostRegistered();
        watcher.terminate();
        if (!watcher.waitForFinished(5000)) {
            watcher.kill();
            watcher.waitForFinished();
        }
        if (available != (mode == QStringLiteral("registered"))) {
            qCritical() << "Unexpected availability:" << mode << available;
            return 1;
        }
        qInfo() << "PASS:" << mode;
    }
    return 0;
}
