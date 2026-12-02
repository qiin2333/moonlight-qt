#pragma once

#ifdef QT_DBUS_LIB
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#endif

inline bool isStatusNotifierHostRegistered()
{
#ifdef QT_DBUS_LIB
    // Qt's own tray availability checks only the watcher service, which
    // may stay alive even when there is no host to display the icon.
    auto request = QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.StatusNotifierWatcher"), QStringLiteral("/StatusNotifierWatcher"),
        QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"));
    request << QStringLiteral("org.kde.StatusNotifierWatcher")
            << QStringLiteral("IsStatusNotifierHostRegistered");
    // This is also called on the GUI thread by the recovery timer. Bound
    // the wait and fail closed if the watcher is unresponsive or malformed.
    const QDBusReply<QDBusVariant> reply(
        QDBusConnection::sessionBus().call(request, QDBus::Block, 250));
    if (reply.isValid()) {
        const QVariant value = reply.value().variant();
        return value.metaType() == QMetaType::fromType<bool>() && value.toBool();
    }
#endif
    return false;
}
