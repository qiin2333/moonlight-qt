#include "backend/pairedcertificate.h"
#include "backend/nvaddress.h"
#include "settings/compatfetcher.h"
#include "versionutils.h"

#include <QCoreApplication>
#include <QFile>
#include <QTcpServer>
#include <QUrl>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>

namespace {
bool require(bool condition, const QString& message, QTextStream& err)
{
    if (!condition) {
        err << "FAIL: " << message << '\n';
    }
    return condition;
}

QSslCertificate certificate(const char* name)
{
    QFile file(QStringLiteral(":/clipboard-test/") + QString::fromLatin1(name));
    return file.open(QIODevice::ReadOnly) ? QSslCertificate(file.readAll()) : QSslCertificate();
}
} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QTextStream err(stderr);
    bool ok = true;

    ok &= require(VersionUtils::parseRelease("v6.2.82+14.g13ca12da.dirty") ==
                      QVersionNumber(6, 2, 82),
                  QStringLiteral("Git build metadata must not alter the release version"), err);
    ok &= require(VersionUtils::parseRelease(" V6.2.82-14-g13ca12da ") == QVersionNumber(6, 2, 82),
                  QStringLiteral("legacy Git suffix and uppercase prefix are accepted"), err);
    ok &= require(VersionUtils::compare(QVersionNumber(1, 2), QVersionNumber(1, 2, 0)) == 0,
                  QStringLiteral("missing trailing segments must compare as zero"), err);
    ok &= require(VersionUtils::compare(QVersionNumber(6, 9), QVersionNumber(6, 10)) < 0,
                  QStringLiteral("version components compare numerically"), err);
    for (const char* invalid : { "", "garbage", "1.2garbage", "1..2", "-1.2", "1.2.2147483648" }) {
        ok &= require(VersionUtils::parseNumeric(QString::fromLatin1(invalid)).isNull(),
                      QStringLiteral("invalid numeric version must not be partially accepted: %1")
                          .arg(invalid),
                      err);
    }

    // Isolate the compatibility cache from the user's real settings.
    QTemporaryDir settingsDirectory;
    ok &= require(settingsDirectory.isValid(), QStringLiteral("isolated settings directory"), err);
    if (!settingsDirectory.isValid()) {
        return 1;
    }
    QCoreApplication::setOrganizationName(QStringLiteral("MoonlightTests"));
    QCoreApplication::setApplicationName(QStringLiteral("SharedHelpers"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDirectory.path());
    QSettings settings;
    const auto local = NvAddress::parse("192.168.2.5");
    const auto remote = NvAddress::parse(" Home.Example.org:50000 ");
    const auto ipv6 = NvAddress::parse("[2001:db8::1]:48000");
    const auto scoped = NvAddress::parse("fe80::7%12");
    ok &= require(!scoped.isNull() && NvAddress::parse(scoped.toString()) == scoped,
                  QStringLiteral("IPv6 scope survives a save and reload"), err);
    const auto named = NvAddress::parse("[fe80::7%en9]:48100");
    QUrl url("https://localhost");
    url.setHost(named.address());
    ok &= require(named.address() == "fe80::7%en9" && url.host() == named.address() &&
                      url.toEncoded().contains("%25en9") &&
                      HostRoute::expand(QHostAddress(named.address()), named.port()) ==
                          QVector<NvAddress>{ named },
                  QStringLiteral("HTTP escapes a named scope once and media uses raw scope"), err);
    HostAddresses mixed;
    mixed.add(named, "LAN");
    mixed.preferred = named;
    ok &= require(mixed.remember(local) && !mixed.remember(local) && mixed.remember(scoped) &&
                      mixed.remember(named) && mixed.manual.size() == 1 &&
                      mixed.candidates(local, local, {}, {}, true) ==
                          QVector<NvAddress>{ named, local, scoped },
                  QStringLiteral("mDNS preserves manual endpoint, zone and preference"), err);
    settings.beginGroup("mixed");
    mixed.save(settings);
    HostAddresses copy;
    copy.load(settings);
    settings.endGroup();
    ok &= require(copy == mixed, QStringLiteral("discovery survives CLI restart"), err);
    const QVector<HostRoute::Sample> paths{ { local, 18, false },
                                            { named, 7, true },
                                            { remote, -1, false } };
    ok &= require(
        HostRoute::order(paths, {}, local).first() == named &&
            HostRoute::order(paths, local, named).first() == local &&
            HostRoute::order(paths, remote, named).at(1) == named &&
            HostRoute::order({ { local, 5, true }, { named, 7, true } }, {}, named).first() ==
                named &&
            HostRoute::order({ { local, 6, true }, { named, -1, true } }, {}, named).first() ==
                local,
        QStringLiteral("direct latency, preferred fallback, jitter and outage"), err);
    ok &= require(
        HostRoute::order({ { local, 11, false }, { named, 11, true } }, {}, local).first() == named,
        QStringLiteral("an on-link route wins a tie with the routed incumbent"), err);
#ifdef Q_OS_MACOS
    for (const auto& candidate : HostRoute::expand(QHostAddress("fe80::7"), DEFAULT_HTTP_PORT)) {
        const auto scope = QHostAddress(candidate.address()).scopeId();
        ok &= require(!scope.isEmpty() && !scope.startsWith("awdl") && !scope.startsWith("llw"),
                      QStringLiteral("no auxiliary Wi-Fi scopes for LAN discovery"), err);
    }
#endif
    QVector<QHostAddress> records;
    for (int i = 1; i <= 10; ++i)
        records.append(QHostAddress(QStringLiteral("2001:db8::%1").arg(i)));
    records.append(QHostAddress(local.address()));
    const auto limited = HostRoute::discoveryCandidates(records, local.port());
    ok &= require(limited.size() == 8 && limited.contains(local),
                  QStringLiteral("late IPv4 answer survives the discovery limit"), err);
    QTcpServer listener;
    if (listener.listen(QHostAddress::LocalHost, 0)) {
        const NvAddress good(QHostAddress(QHostAddress::LocalHost), listener.serverPort());
        QTcpServer closed;
        closed.listen(QHostAddress::LocalHost, 0);
        const NvAddress bad(QHostAddress(QHostAddress::LocalHost), closed.serverPort());
        closed.close();
        ok &= require(HostRoute::measure({ bad, good }, {}, bad).first() == good,
                      QStringLiteral("real loopback TCP fallback"), err);
    } else {
        ok = false;
    }
    const QString expanded = QStringLiteral("2001:0db8:0:0:0:0:0:1");
    ok &= require(NvAddress::parse(expanded).matchesHostInput(expanded) &&
                      ipv6.matchesHostInput(expanded) && ipv6.matchesHostInput("2001:DB8::1") &&
                      ipv6.matchesHostInput("[2001:0db8::1]:48000") &&
                      !ipv6.matchesHostInput("[2001:db8::1]:47989") &&
                      !ipv6.matchesHostInput("2001:db8::2") &&
                      scoped.matchesHostInput("fe80:0:0:0:0:0:0:7%12") &&
                      !scoped.matchesHostInput("fe80::7%13"),
                  QStringLiteral("CLI IPv6 matching preserves explicit ports and scopes"), err);
    ok &= require(remote.matchesHostInput("HOME.example.org") &&
                      remote.matchesHostInput("home.example.org:50000") &&
                      !remote.matchesHostInput("home.example.org:50001"),
                  QStringLiteral("CLI hostname matching preserves explicit ports"), err);
    ok &= require(local.port() == DEFAULT_HTTP_PORT && remote.address() == "home.example.org" &&
                      remote.port() == 50000 && ipv6.toString() == "[2001:db8::1]:48000" &&
                      NvAddress::parse("2001:db8::1").port() == DEFAULT_HTTP_PORT,
                  QStringLiteral("host names, IPv4 and IPv6 with optional ports"), err);
    for (const char* invalid : { "", ":5000", "host:", "host:0", "host:65536", "host:abc",
                                 "host/path", "user@host", "[::1", "http://host", "a b" }) {
        ok &= require(NvAddress::parse(invalid).isNull(),
                      QStringLiteral("invalid address accepted: %1").arg(invalid), err);
    }
    settings.beginWriteArray("hosts", 1);
    settings.setArrayIndex(0);
    settings.setValue("manualaddress", local.address());
    settings.setValue("manualport", local.port());
    settings.endArray();
    settings.beginReadArray("hosts");
    settings.setArrayIndex(0);
    HostAddresses routes;
    routes.load(settings);
    settings.endArray();
    ok &= require(routes.indexOf(local) == 0 && routes.add(remote, " Office ") &&
                      !routes.add(NvAddress::parse("HOME.example.org:50000")) && routes.add(ipv6) &&
                      routes.add(NvAddress::parse("home.example.org:50001")),
                  QStringLiteral("migrate single endpoint, deduplicate by host and port"), err);
    routes.preferred = ipv6;
    settings.beginWriteArray("hosts", 1);
    settings.setArrayIndex(0);
    routes.save(settings);
    settings.endArray();
    settings.sync();
    QSettings saved;
    saved.beginReadArray("hosts");
    saved.setArrayIndex(0);
    HostAddresses restored;
    restored.load(saved);
    ok &= require(restored == routes && restored.manual.at(1).second == "Office" &&
                      saved.value("manualaddress").toString() == local.address(),
                  QStringLiteral("persist all endpoints, labels, priority and legacy key"), err);
    saved.endArray();
    const auto order = restored.candidates(remote, local, remote, ipv6, true);
    ok &= require(order.size() == 4 && order.at(0) == ipv6 && order.at(1) == local &&
                      order.at(2) == remote && order.last().port() == 50001,
                  QStringLiteral("preferred precedes LAN, active and manual fallback addresses"),
                  err);
    restored.preferred = {};
    restored.manual.removeAt(1);
    restored.save(settings);
    routes.load(settings);
    ok &= require(routes == restored && routes.indexOf(remote) < 0 &&
                      routes.candidates(local, local, {}, {}, false).first() == local,
                  QStringLiteral("return to automatic selection and remove a manual route"), err);
    ok &= require(CompatFetcher::isGfeVersionSupported("99.0"),
                  QStringLiteral("missing compatibility data remains permissive"), err);
    settings.setValue("latestsupportedversion-v1", "3.27");
    ok &= require(CompatFetcher::isGfeVersionSupported("3.27.0"),
                  QStringLiteral("equivalent GFE version is supported"), err);
    ok &= require(CompatFetcher::isGfeVersionSupported("3.26.99"),
                  QStringLiteral("older GFE version is supported"), err);
    ok &= require(!CompatFetcher::isGfeVersionSupported("3.28"),
                  QStringLiteral("newer GFE version is rejected"), err);
    ok &= require(CompatFetcher::isGfeVersionSupported("3.28garbage"),
                  QStringLiteral("malformed GFE version remains permissive"), err);
    settings.setValue("latestsupportedversion-v1", "garbage");
    ok &= require(CompatFetcher::isGfeVersionSupported("99.0"),
                  QStringLiteral("malformed compatibility data remains permissive"), err);

    const QSslCertificate pinned = certificate("server.pem");
    const QSslCertificate other = certificate("other.pem");
    ok &= require(!pinned.isNull() && !other.isNull(), QStringLiteral("certificate fixtures load"),
                  err);
    ok &= require(PairedCertificate::matches(pinned, pinned),
                  QStringLiteral("paired leaf certificate matches"), err);
    ok &= require(!PairedCertificate::matches(pinned, other),
                  QStringLiteral("unpaired certificate is rejected"), err);
    ok &= require(!PairedCertificate::matches(QSslCertificate(), QSslCertificate()),
                  QStringLiteral("two missing certificates never match"), err);
    ok &= require(PairedCertificate::canIgnoreErrors(
                      pinned, { QSslError(QSslError::SelfSignedCertificate, pinned),
                                QSslError(QSslError::HostNameMismatch, pinned) }),
                  QStringLiteral("paired self-signed/IP-address TLS errors may be ignored"), err);
    ok &= require(!PairedCertificate::canIgnoreErrors(
                      pinned, { QSslError(QSslError::SelfSignedCertificate, pinned),
                                QSslError(QSslError::SelfSignedCertificate, other) }),
                  QStringLiteral("mixed certificate errors must not be ignored"), err);
    ok &= require(
        !PairedCertificate::canIgnoreErrors(pinned, { QSslError(QSslError::NoPeerCertificate) }),
        QStringLiteral("TLS errors without a certificate must not be ignored"), err);

    if (ok) {
        QTextStream(stdout) << "shared_helpers=passed\n";
    }
    return ok ? 0 : 1;
}
