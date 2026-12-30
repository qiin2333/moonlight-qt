#pragma once

#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QNetworkInterface>
#include <QProcess>

namespace AwdlGuard {

// Compiled-in script. The only variable input is our numeric PID. Do not
// execute code from a writable helper file or pass settings to the shell.
inline QString watcher()
{
    return QString::fromLatin1(R"SH(
umask 077
owner=$1
lock=/var/run/moonlight-qt-awdl.guard
external() {
    [ -e /Library/LaunchDaemons/local.moonlightqt.awdl.plist ] ||
    /bin/launchctl print system/local.moonlightqt.awdl >/dev/null 2>&1
}
alive() {
    /bin/ps -p "$owner" -o lstart=
}
up() {
    /sbin/ifconfig awdl0 | /usr/bin/grep -Eq 'flags=[^<]*<UP[,>]'
}
external && exit 0
birth=$(alive) || exit 0
[ -n "$birth" ] || exit 0
/bin/mkdir "$lock" || exit 0
changed=0
cleanup() {
    trap - EXIT HUP INT TERM
    if [ "$changed" = 1 ] && ! external; then
        up || /sbin/ifconfig awdl0 up || /usr/bin/logger -t Moonlight "AWDL restore failed"
    fi
    /bin/rmdir "$lock"
}
trap cleanup EXIT
trap 'exit 0' HUP INT TERM
up || exit 0
changed=1
while [ "$(alive)" = "$birth" ] && ! external; do
    if up; then
        /sbin/ifconfig awdl0 down || exit 1
    fi
    /bin/sleep 2
done
)SH");
}

inline void start()
{
    if (QFileInfo::exists("/Library/LaunchDaemons/local.moonlightqt.awdl.plist") ||
        QFileInfo::exists("/var/run/moonlight-qt-awdl.guard") ||
        !QNetworkInterface::interfaceFromName("awdl0").flags().testFlag(QNetworkInterface::IsUp)) {
        qInfo() << "Skipping AWDL management (external guard, absent or already down)";
        return;
    }
    // Authorize just this temporary watcher. No installed service or sudoers
    // change. The detached watcher also sees crashes and SIGKILL of the app.
    const QString script =
        QStringLiteral("on run argv\n"
                       "do shell script \"/bin/sh -c \" & quoted form of (item 1 of argv) & "
                       "\" moonlight \" & quoted form of (item 2 of argv) & "
                       "\" </dev/null >/dev/null 2>&1 &\" with administrator privileges\n"
                       "end run");
    auto process = new QProcess(QCoreApplication::instance());
    QObject::connect(process, &QProcess::errorOccurred, process,
                     [](auto) { qWarning() << "AWDL authorization unavailable"; });
    QObject::connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), process,
                     [process](int code, auto) {
                         if (code)
                             qWarning() << "AWDL authorization declined or failed, continuing";
                         else
                             qInfo() << "AWDL watcher requested";
                         process->deleteLater();
                     });
    process->start("/usr/bin/osascript", { "-e", script, watcher(),
                                           QString::number(QCoreApplication::applicationPid()) });
}

} // namespace AwdlGuard
