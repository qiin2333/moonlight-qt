#include "easytier.h"
#ifdef Q_OS_MACOS
#include <QLibrary>
#else
#include <windows.h>
#include <sddl.h>
#endif
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QUuid>
#include <QVector>

namespace EasyTier {
namespace {
constexpr int udpOffsets[] = { 9, 10, 11, 12 };

int usbPort(const QJsonObject& config, int base)
{
    const int configured = config.value("usb_forwarding_port").toInt();
    return configured >= 1 && configured <= 65535 ? configured : base + 7;
}

#ifdef Q_OS_WIN
const char coreHash[] = "19d4d9df7ae48b14ff86c604821f44fedfd640261d307791a545f7405033c9c1";
const char wintunHash[] = "e5da8447dc2c320edc0fc52fa01885c103de8c118481f683643cacc3220dafce";

bool matches(const QString& path, const char* expected)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file) &&
           hash.result().toHex() == expected;
}

#endif

// JSON basic strings also quote the printable input used in these TOML fields.
QByteArray quoted(const QString& s)
{
    auto array = QJsonDocument(QJsonArray{ s }).toJson(QJsonDocument::Compact);
    return array.mid(1, array.size() - 2);
}

struct Runtime final : Route
{
    QTemporaryDir dir;
    QVector<int> tcpForwardOffsets;
#ifdef Q_OS_MACOS
    QLibrary library{ QCoreApplication::applicationDirPath() +
                      "/../Frameworks/libeasytier_ffi.dylib" };
    QByteArray instance;
    struct KeyValuePair
    {
        const char* key;
        const char* value;
    };
    using Collect = int (*)(KeyValuePair*, size_t);
    using FreeString = void (*)(const char*);
    using Stop = int (*)(const char* const*, size_t);
    Collect collect = nullptr;
    FreeString freeString = nullptr;
    Stop stop = nullptr;

    ~Runtime() override
    {
        if (!instance.isEmpty()) {
            const char* name = instance.constData();
            stop(&name, 1);
        }
    }

    bool running() const
    {
        // Created and Stopped both have running=false in the upstream status.
        // Our FFI build also exposes the underlying instance state.
        if (!collect || !freeString || instance.isEmpty())
            return true;

        int capacity = 8;
        while (capacity <= 1024) {
            QVector<KeyValuePair> infos(capacity);
            const int count = collect(infos.data(), size_t(capacity));
            if (count < 0)
                return true;

            bool found = false;
            bool stopped = false;
            for (int i = 0; i < count; ++i) {
                if (infos[i].key && instance == infos[i].key) {
                    found = true;
                    if (infos[i].value) {
                        const auto info = QJsonDocument::fromJson(infos[i].value).object();
                        stopped = info.value("moonlight_instance_state").toString() == "Stopped";
                    }
                }
                freeString(infos[i].key);
                freeString(infos[i].value);
            }
            if (found)
                return !stopped;
            if (count < capacity)
                return false;
            capacity *= 2;
        }
        return true;
    }

    bool writePrivate(const QString& path, const QByteArray& data)
    {
        QFile file(path);
        return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
               file.write(data) == data.size() && file.flush();
    }
#else
    HANDLE job = nullptr, process = nullptr;
    QList<HANDLE> files;

    ~Runtime() override
    {
        if (job)
            CloseHandle(job);
        if (process) {
            WaitForSingleObject(process, 3000);
            CloseHandle(process);
        }
        for (HANDLE file : files)
            CloseHandle(file);
    }

    bool writePrivate(const QString& path, const QByteArray& data)
    {
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;OW)(A;;FA;;;SY)",
                                                                  SDDL_REVISION_1, &sd, nullptr))
            return false;
        SECURITY_ATTRIBUTES sa{ sizeof(sa), sd, FALSE };
        HANDLE file = CreateFileW((LPCWSTR)path.utf16(), GENERIC_WRITE | DELETE,
                                  FILE_SHARE_READ | FILE_SHARE_DELETE, &sa, CREATE_NEW,
                                  FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        LocalFree(sd);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        files.append(file);
        DWORD written;
        return WriteFile(file, data.constData(), DWORD(data.size()), &written, nullptr) &&
               written == DWORD(data.size());
    }

    bool running() const { return WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
#endif

    bool start(const QJsonObject& record, const QString& address)
    {
#ifdef Q_OS_MACOS
        if (!dir.isValid())
            return false;
#else
        const QDir bundle(QCoreApplication::applicationDirPath() + "/EasyTier-Strict");
        const QString core = bundle.filePath("easytier-core.exe");
        if (!dir.isValid() || !matches(core, coreHash) ||
            !matches(bundle.filePath("wintun.dll"), wintunHash))
            return false;
#endif
        auto config = record.value("config").toObject();
        auto hostKey = config.value("host_public_key").toString();
        auto hostIp = config.value("host_virtual_ipv4").toString();
        int base = config.value("http_port").toInt();
        const int usbOffset = usbPort(config, base) - base;
        tcpForwardOffsets = { -5, 0, 21 };
        if (!tcpForwardOffsets.contains(usbOffset))
            tcpForwardOffsets.append(usbOffset);
        const QString trust = dir.filePath("hosts.json");
        auto b64 = [](const QString& hex) {
            return QString::fromLatin1(QByteArray::fromHex(hex.toLatin1()).toBase64());
        };
        QJsonObject entry{ { "pubkey", b64(hostKey) },
                           { "groups", QJsonArray() },
                           { "allow_relay", false },
                           { "allowed_proxy_cidrs", QJsonArray() },
                           { "reusable", true },
                           { "expiry_unix", 4102444800.0 },
                           { "created_at_unix", double(QDateTime::currentSecsSinceEpoch()) } };
        if (!writePrivate(trust, QJsonDocument(QJsonObject{ { hostKey, entry } }).toJson()))
            return false;
        QByteArray toml;
        auto field = [&](const char* key, const QString& value) {
            toml += key + QByteArray(" = ") + quoted(value) + '\n';
        };
        const auto name = QUuid::createUuid().toString(QUuid::WithoutBraces);
        field("instance_name", name);
        field("hostname", "MoonlightQt");
        field("ipv4", config.value("client_virtual_ipv4").toString() + "/24");
        field("credential_file", trust);
        toml += "dhcp = false\nlisteners = [\"udp://0.0.0.0:0\", "
                "\"tcp://0.0.0.0:0\"]\n[network_identity]\n";
        field("network_name", config.value("network_name").toString());
        toml += "[secure_mode]\nenabled = true\n";
        field("local_private_key", b64(record.value("secret").toString()));
        field("local_public_key", b64(record.value("public").toString()));
        QJsonArray peers = config.value("backups").toArray();
        peers.prepend(config.value("discovery_peer"));
        for (const auto& peer : peers) {
            toml += "[[peer]]\n";
            field("uri", peer.toString());
        }
        auto forward = [&](const char* protocol, int offset) {
            auto port = ":" + QString::number(base + offset);
            toml += "[[port_forward]]\n";
            field("proto", protocol);
            field("bind_addr", address + port);
            field("dst_addr", hostIp + port);
        };
        for (int offset : tcpForwardOffsets)
            forward("tcp", offset);
        for (int offset : udpOffsets)
            forward("udp", offset);
        toml += R"([flags]
no_tun = true
p2p_only = true
enable_encryption = true
disable_relay_data = true
bind_device = false
disable_upnp = true
latency_first = false
enable_ipv6 = true
enable_exit_node = false
proxy_forward_by_system = false
enable_kcp_proxy = false
disable_kcp_input = true
enable_quic_proxy = false
disable_quic_input = true
[experimental_strict_data]
advertise_v1 = true
require_v1 = true
)";
        toml += "expected_peer_keys = [" + quoted("0:" + hostKey) + "]\n";
#ifdef Q_OS_MACOS
        // Tokio worker threads live for the lifetime of the process.
        library.setLoadHints(QLibrary::PreventUnloadHint);
        using Start = int (*)(const char*);
        auto startInstance = reinterpret_cast<Start>(library.resolve("run_network_instance"));
        collect = reinterpret_cast<Collect>(library.resolve("collect_network_infos"));
        freeString = reinterpret_cast<FreeString>(library.resolve("free_string"));
        stop = reinterpret_cast<Stop>(library.resolve("delete_network_instance"));
        if (!startInstance || !collect || !freeString || !stop ||
            startInstance(toml.constData()) != 0)
            return false;
        instance = name.toUtf8();
        bool ok = true;
#else
        const QString path = dir.filePath("client.toml");
        if (!writePrivate(path, toml))
            return false;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        job = CreateJobObjectW(nullptr, nullptr);
        if (!job ||
            !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)))
            return false;
        QTcpServer reservation;
        if (!reservation.listen(QHostAddress::LocalHost))
            return false;
        auto cmd = QStringLiteral("\"%1\" --config-file \"%2\" --rpc-portal 127.0.0.1:%3 "
                                  "--rpc-portal-whitelist 192.0.2.0/24 --disable-env-parsing "
                                  "--console-log-level off --file-log-level off")
                       .arg(QDir::toNativeSeparators(core), QDir::toNativeSeparators(path))
                       .arg(reservation.serverPort())
                       .toStdWString();
        reservation.close();
        auto systemRoot = qEnvironmentVariable("SystemRoot");
        auto env = (QStringLiteral("SystemRoot=") + systemRoot + QChar(0) + "PATH=" + systemRoot +
                    "/System32" + QChar(0))
                       .toStdWString();
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW((LPCWSTR)core.utf16(), cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT,
                            env.data(), (LPCWSTR)bundle.absolutePath().utf16(), &si, &pi))
            return false;
        process = pi.hProcess;
        bool ok = AssignProcessToJobObject(job, process) && ResumeThread(pi.hThread) != DWORD(-1);
        if (!ok)
            TerminateProcess(process, 1);
        CloseHandle(pi.hThread);
#endif
        endpoint = NvAddress(address, quint16(base));
        return ok;
    }
};
QMutex mutex;
QHash<QByteArray, std::weak_ptr<Runtime>> routes;

QByteArray key(const Host& host)
{
    return QCryptographicHash::hash(host.uuid.toUtf8() + host.certificate.toDer(),
                                    QCryptographicHash::Sha256);
}
}

std::shared_ptr<Route> current(const Host& host)
{
    QMutexLocker lock(&mutex);
    auto route = routes.value(key(host)).lock();
    return route && route->running() ? route : nullptr;
}

std::shared_ptr<Route> acquire(const Host& host, bool* portsInUse)
{
    if (portsInUse)
        *portsInUse = false;
    if (auto route = current(host))
        return route;
    auto record = readRecord(host);
    if (record.value("config").toObject().isEmpty())
        return {};
    QMutexLocker lock(&mutex);
    auto digest = key(host);
    if (auto live = routes.value(digest).lock()) {
        if (live->running())
            return live;
    }
    auto route = std::make_shared<Runtime>();
#ifdef Q_OS_MACOS
    // Darwin only assigns 127.0.0.1 to lo0 by default. Keep overlapping
    // forwarding ports exclusive until the previous host releases its lease.
    const QString address = QStringLiteral("127.0.0.1");
    const int base = record.value("config").toObject().value("http_port").toInt();
    const int usbOffset = usbPort(record.value("config").toObject(), base) - base;
    QVector<int> tcpForwardOffsets = { -5, 0, 21 };
    if (!tcpForwardOffsets.contains(usbOffset))
        tcpForwardOffsets.append(usbOffset);
    for (const auto& weak : routes) {
        if (auto other = weak.lock()) {
            if (!other->running())
                continue;
            const int delta = base - other->endpoint.port();
            auto overlaps = [delta](const auto& currentOffsets, const auto& otherOffsets) {
                for (int a : currentOffsets)
                    for (int b : otherOffsets)
                        if (delta == b - a)
                            return true;
                return false;
            };
            if (overlaps(tcpForwardOffsets, other->tcpForwardOffsets) ||
                overlaps(udpOffsets, udpOffsets)) {
                if (portsInUse)
                    *portsInUse = true;
                return {};
            }
        }
    }
#else
    // Distinct loopback endpoints let hosts with the same base port coexist.
    QString address = QStringLiteral("127.%1.%2.%3")
                          .arg(1 + quint8(digest[0]) % 254)
                          .arg(quint8(digest[1]))
                          .arg(1 + quint8(digest[2]) % 254);
#endif
    if (!route->start(record, address)) {
        qWarning() << "EasyTier route startup failed for host" << host.uuid;
        return {};
    }
    routes.insert(digest, route);
    return route;
}
}
