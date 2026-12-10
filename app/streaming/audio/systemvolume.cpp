#include "systemvolume.h"
#include "../video/overlaymenupanel.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#ifdef Q_OS_WIN
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#elif defined(Q_OS_MACOS)
#include <CoreAudio/CoreAudio.h>
#include <AudioToolbox/AudioToolbox.h>
#elif defined(Q_OS_LINUX)
#include <algorithm>
#include <QVector>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#endif

namespace SystemVolume {

#ifdef Q_OS_WIN
State queryOrSet(const QString& expectedDevice, int percent)
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE)
        return {};
    struct Apartment
    {
        bool owned;
        ~Apartment()
        {
            if (owned)
                CoUninitialize();
        }
    } apartment{ SUCCEEDED(init) };
    using Microsoft::WRL::ComPtr;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) ||
        FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(volume.GetAddressOf()))))
        return {};
    LPWSTR rawId = nullptr;
    if (FAILED(device->GetId(&rawId)))
        return {};
    const QString id = QString::fromWCharArray(rawId);
    CoTaskMemFree(rawId);
    if (percent >= 0 && expectedDevice == id &&
        FAILED(volume->SetMasterVolumeLevelScalar(qBound(0, percent, 100) / 100.0f, nullptr)))
        return {};
    float value;
    if (FAILED(volume->GetMasterVolumeLevelScalar(&value)))
        return {};
    return { id, qRound(value * 100) };
}
#elif defined(Q_OS_MACOS)
State queryOrSet(const QString& expectedDevice, int percent)
{
    AudioObjectPropertyAddress address{ kAudioHardwarePropertyDefaultOutputDevice,
                                        kAudioObjectPropertyScopeGlobal,
                                        kAudioObjectPropertyElementMaster };
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size,
                                   &device) != noErr ||
        device == kAudioObjectUnknown)
        return {};
    address = { kAudioHardwareServiceDeviceProperty_VirtualMasterVolume,
                kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMaster };
    Boolean writable = false;
    if (!AudioObjectHasProperty(device, &address) ||
        AudioObjectIsPropertySettable(device, &address, &writable) != noErr || !writable)
        return {};
    const QString id = QString::number(device);
    Float32 value;
    size = sizeof(value);
    if (percent >= 0 && expectedDevice == id) {
        value = qBound(0, percent, 100) / 100.0f;
        if (AudioObjectSetPropertyData(device, &address, 0, nullptr, size, &value) != noErr)
            return {};
    }
    if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &value) != noErr)
        return {};
    return { id, qRound(value * 100) };
}
#elif defined(Q_OS_LINUX)
static std::optional<QString> runMixer(const QString& program, const QStringList& args)
{
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    process.setProcessEnvironment(env);
    process.start(program, args);
    if (!process.waitForFinished(1000) || process.exitStatus() != QProcess::NormalExit ||
        process.exitCode() != 0)
        return std::nullopt;
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

State queryOrSet(const QString& expectedDevice, int percent)
{
#ifdef STEAM_LINK
    // The embedded client may expose an ALSA hardware mixer with no desktop sound server.
    const QString mixer = QStandardPaths::findExecutable(QStringLiteral("amixer"));
    if (!mixer.isEmpty()) {
        const auto card = runMixer(mixer, { "-D", "default", "info" });
        if (card && !card->isEmpty()) {
            const QString id = "alsa:" + card->section('\n', 0, 0);
            QStringList args{ "-M", "-D", "default", "sget", "Master" };
            if (percent >= 0 && expectedDevice == id) {
                args[3] = "sset";
                args << QString::number(qBound(0, percent, 100)) + '%';
            }
            const auto levels = runMixer(mixer, args);
            if (levels && levels->contains(QStringLiteral("pvolume"))) {
                const auto match =
                    QRegularExpression(QStringLiteral(R"(Playback[^\n]*?\[(\d+)%\])"))
                        .match(*levels);
                if (match.hasMatch())
                    return { id, qBound(0, match.captured(1).toInt(), 100) };
            }
        }
    }
#endif
    const QString wp = QStandardPaths::findExecutable(QStringLiteral("wpctl"));
    if (!wp.isEmpty()) {
        const auto info = runMixer(wp, { "inspect", "@DEFAULT_AUDIO_SINK@" });
        if (info) {
            const auto node = QRegularExpression(QStringLiteral("^id (\\d+),")).match(*info);
            if (node.hasMatch()) {
                const QString target = node.captured(1);
                const QString id = "wp:" + target;
                if (percent >= 0 && expectedDevice == id &&
                    !runMixer(wp, { "set-volume", target,
                                    QString::number(qBound(0, percent, 100)) + '%' }))
                    return {};
                const auto value = runMixer(wp, { "get-volume", target });
                if (value) {
                    const auto match =
                        QRegularExpression(QStringLiteral("^Volume: ([0-9.]+)")).match(*value);
                    if (match.hasMatch())
                        return { id, qBound(0, qRound(match.captured(1).toDouble() * 100), 100) };
                }
            }
        }
    }
    const QString pactl = QStandardPaths::findExecutable(QStringLiteral("pactl"));
    if (pactl.isEmpty())
        return {};
    const auto sink = runMixer(pactl, { "get-default-sink" });
    if (!sink || sink->isEmpty())
        return {};
    const QString id = "pulse:" + *sink;
    auto readChannels = [&] {
        QVector<qint64> channels;
        const auto output = runMixer(pactl, { "get-sink-volume", *sink });
        if (output) {
            auto matches =
                QRegularExpression(QStringLiteral(R"((\d+)\s*/\s*\d+%)")).globalMatch(*output);
            while (matches.hasNext())
                channels.append(matches.next().captured(1).toLongLong());
        }
        return channels;
    };
    auto channels = readChannels();
    if (channels.isEmpty())
        return {};
    constexpr qint64 normal = 65536; // PA_VOLUME_NORM
    qint64 peak = *std::max_element(channels.cbegin(), channels.cend());
    if (percent >= 0 && expectedDevice == id) {
        const qint64 target = normal * qBound(0, percent, 100) / 100;
        QStringList args{ "set-sink-volume", *sink };
        for (qint64 channel : channels)
            args << QString::number(peak ? (channel * target + peak / 2) / peak : target);
        if (!runMixer(pactl, args))
            return {};
        channels = readChannels();
        if (channels.isEmpty())
            return {};
        peak = *std::max_element(channels.cbegin(), channels.cend());
    }
    return { id, qBound(0, qRound(100.0 * peak / normal), 100) };
}
#else
State queryOrSet(const QString&, int)
{
    return {};
}
#endif

// Serialize queries and writes off the event loop. Keep only the most recent
// drag position and never replay it against a newly selected output device.
class Controller : public QObject
{
public:
    explicit Controller(OverlayMenuPanel* panel) : QObject(panel), panel(panel)
    {
        timer.setInterval(800);
        connect(&timer, &QTimer::timeout, this, [this] {
            if (!this->panel->volumePageVisible())
                timer.stop();
            else
                start();
        });
        connect(panel, &OverlayMenuPanel::volumePageOpened, this, [this] {
            timer.start();
            start();
        });
        connect(panel, &OverlayMenuPanel::systemVolumeRequested, this, [this](int value) {
            pending = value;
            start();
        });
        connect(&watcher, &QFutureWatcher<State>::finished, this, [this] {
            const State result = watcher.result();
            if (result.device != device) {
                pending = -1;
                this->panel->setSystemVolume(-1); // cancel any drag targeting the old endpoint
            }
            device = result.device;
            busy = false;
            if (pending >= 0)
                start();
            else
                this->panel->setSystemVolume(result.percent);
        });
    }

private:
    void start()
    {
        if (busy)
            return;
        busy = true;
        const QString target = device;
        const int value = pending;
        pending = -1;
        watcher.setFuture(QtConcurrent::run([target, value] { return queryOrSet(target, value); }));
    }
    OverlayMenuPanel* panel;
    QTimer timer;
    QFutureWatcher<State> watcher;
    QString device;
    int pending = -1;
    bool busy = false;
};

void attach(OverlayMenuPanel* panel)
{
    new Controller(panel);
}
}
