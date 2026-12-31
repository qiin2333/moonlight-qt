#include "settings/streamingpreferences.h"

#include <Limelight.h>
#include <QCoreApplication>
#include <QMetaProperty>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>

// Display environment detection is unrelated to the preference being tested.
namespace WMUtils {
bool isRunningWayland()
{
    return false;
}
bool isGpuSlow()
{
    return false;
}
}

static bool require(bool condition, const char* message)
{
    if (!condition) {
        QTextStream(stderr) << "FAIL: " << message << '\n';
    }
    return condition;
}

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QTemporaryDir settingsDir;
    if (!require(settingsDir.isValid(), "temporary settings directory")) {
        return 1;
    }
    QCoreApplication::setOrganizationName(QStringLiteral("MoonlightTests"));
    QCoreApplication::setApplicationName(QStringLiteral("PyrowavePreferences"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDir.path());

    qunsetenv("COLOR_SPACE_OVERRIDE");
    qunsetenv("COLOR_RANGE_OVERRIDE");
    qunsetenv("MOONLIGHT_ENABLE_PYROWAVE");
    auto* prefs = StreamingPreferences::get();
    bool ok = true;
    const auto defaults = prefs->resolutionPresets;
    const auto rates = prefs->frameRatePresets;
    ok &= require(defaults.contains("1920x1080") && rates.contains("60"),
                  "existing profiles retain desktop display choices");
    prefs->resolutionPresets = QStringList{ "1080x1920", "3440x1440" };
    prefs->frameRatePresets = QStringList{ "117" };
    prefs->save();
    prefs->reload();
    ok &= require(prefs->resolutionPresets == QStringList{ "1080x1920", "3440x1440" } &&
                      prefs->frameRatePresets == QStringList{ "117" } && prefs->width == 1920 &&
                      prefs->height == 1080 && prefs->fps == 60,
                  "saved choices survive reload without changing the active mode");
    prefs->resolutionPresets.clear();
    prefs->frameRatePresets.clear();
    prefs->save();
    prefs->reload();
    ok &= require(prefs->resolutionPresets.isEmpty() && prefs->frameRatePresets.isEmpty(),
                  "explicitly empty lists stay empty");
    prefs->resolutionPresets = defaults;
    prefs->frameRatePresets = rates;
    prefs->save();
    ok &= require(prefs->playbackVolume == 100, "fresh profiles play at full volume");
    for (const int level : { 0, 37, 100 }) {
        const bool savedMute = prefs->muteOnFocusLoss;
        prefs->muteOnFocusLoss = !savedMute;
        prefs->savePlaybackVolume(level);
        prefs->reload();
        ok &= require(prefs->playbackVolume == level, "playback volume survives reload");
        ok &= require(prefs->muteOnFocusLoss == savedMute,
                      "volume does not persist other stream overrides");
    }
    QSettings().setValue("playbackVolume", 150);
    prefs->reload();
    ok &= require(prefs->playbackVolume == 100, "stored volume cannot amplify playback");
    ok &= require(prefs->closeAction == StreamingPreferences::CA_EXIT,
                  "fresh profiles exit on close");
    for (auto action : { StreamingPreferences::CA_ASK, StreamingPreferences::CA_MINIMIZE_TO_TRAY,
                         StreamingPreferences::CA_EXIT }) {
        prefs->closeAction = action;
        prefs->save();
        prefs->reload();
        ok &= require(prefs->closeAction == action, "saved close action survives reload");
    }
    QSettings().setValue(QStringLiteral("closeaction"), 99);
    prefs->reload();
    ok &=
        require(prefs->closeAction == StreamingPreferences::CA_EXIT, "invalid close action exits");

    ok &= require(prefs->videoCodecConfig == StreamingPreferences::VCC_AUTO,
                  "PyroWave defaults to disabled");
    ok &=
        require(!prefs->pyrowaveForcedByEnvironment(), "environment override defaults to disabled");
    qputenv("MOONLIGHT_ENABLE_PYROWAVE", "1");
    ok &= require(prefs->pyrowaveForcedByEnvironment(), "environment override enables PyroWave");
    ok &= require(prefs->videoCodecConfig == StreamingPreferences::VCC_AUTO,
                  "environment opt-in does not change the saved preference");
    qputenv("MOONLIGHT_ENABLE_PYROWAVE", "0");
    ok &= require(!prefs->pyrowaveForcedByEnvironment(), "zero does not enable PyroWave");
    qputenv("MOONLIGHT_ENABLE_PYROWAVE", "2");
    ok &= require(!prefs->pyrowaveForcedByEnvironment(), "only the explicit opt-in is accepted");
    qputenv("MOONLIGHT_ENABLE_PYROWAVE", "true");
    ok &= require(!prefs->pyrowaveForcedByEnvironment(), "non-numeric opt-in is ignored");
    qunsetenv("MOONLIGHT_ENABLE_PYROWAVE");
#ifdef HAVE_PYROWAVE
    ok &= require(prefs->pyrowaveAvailable(), "enabled build exposes PyroWave");
#else
    ok &= require(!prefs->pyrowaveAvailable(), "disabled build hides PyroWave availability");
#endif
    using P = StreamingPreferences;
    // Every saved decoder/renderer combination must resolve to the dedicated
    // PyroWave path, while all conventional codecs keep the original choice.
    for (auto savedDecoder : { P::VDS_AUTO, P::VDS_FORCE_SOFTWARE, P::VDS_FORCE_HARDWARE }) {
        for (auto savedRenderer :
             { P::RS_AUTO, P::RS_VULKAN, P::RS_METAL, P::RS_AVSBDL, P::RS_PROBE_ONLY }) {
            auto decoder = savedDecoder;
            auto renderer = savedRenderer;
            P::resolveVideoPipeline(VIDEO_FORMAT_PYROWAVE, decoder, renderer);
            ok &= require(decoder == P::VDS_FORCE_HARDWARE && renderer == P::RS_VULKAN,
                          "PyroWave selects its dedicated pipeline");
            for (int format : { VIDEO_FORMAT_H264, VIDEO_FORMAT_H265, VIDEO_FORMAT_AV1_MAIN8 }) {
                decoder = savedDecoder;
                renderer = savedRenderer;
                P::resolveVideoPipeline(format, decoder, renderer);
                ok &= require(decoder == savedDecoder && renderer == savedRenderer,
                              "legacy fallback preserves decoder and renderer");
            }
        }
    }
    ok &= require(P::getPyrowaveBitrate(1280, 720, 60, false) == 125000, "720p quality anchor");
    ok &= require(P::getPyrowaveBitrate(1920, 1080, 60, false) == 220000, "1080p quality anchor");
    ok &= require(P::getPyrowaveBitrate(3840, 2160, 60, false) == 300000, "4K quality anchor");
    ok &= require(P::getPyrowaveBitrate(3840, 2160, 120, false) == 600000, "linear FPS scaling");
    ok &= require(P::getPyrowaveBitrate(3840, 2160, 120, true) == 720000, "HDR headroom");
    ok &= require(P::getPyrowaveBitrate(3840, 2160, 240, true) == 800000, "client ceiling");
    ok &= require(P::getPyrowaveBitrate(0, 2160, 60, false) == 500, "invalid dimensions bounded");
    ok &= require(P::getDefaultBitrate(1920, 1080, 60, false) == 20000,
                  "legacy recommendation unchanged");

    prefs->width = 1920;
    prefs->height = 1080;
    prefs->fps = 60;
    prefs->enableHdr = false;
    prefs->enableYUV444 = false;
    prefs->streamResolutionScale = false;
    prefs->videoDecoderSelection = P::VDS_FORCE_SOFTWARE;
    prefs->rendererSelection = P::RS_METAL;
    prefs->bitrateKbps = 42000;
    const int index = prefs->metaObject()->indexOfProperty("videoCodecConfig");
    ok &= require(index >= 0, "codec preference available to QML");
    if (index >= 0) {
        const QMetaProperty property = prefs->metaObject()->property(index);
        ok &= require(property.isWritable() && property.hasNotifySignal(),
                      "codec writable and observable");
        ok &= require(property.write(prefs, QVariant::fromValue(P::VCC_FORCE_PYROWAVE)),
                      "select PyroWave through QML property");
    }
    ok &= require(prefs->videoCodecConfig == P::VCC_FORCE_PYROWAVE && prefs->pyrowaveRequested() &&
                      prefs->legacyVideoCodecConfig() == P::VCC_AUTO,
                  "PyroWave opt-in with automatic fallback");
    ok &= require(prefs->videoDecoderSelection == P::VDS_FORCE_SOFTWARE &&
                      prefs->rendererSelection == P::RS_METAL,
                  "selecting PyroWave does not rewrite legacy pipeline preferences");
    ok &= require(prefs->bitrateKbps == 220000, "missing PyroWave bitrate gets a default");
    ok &= require(prefs->setProperty("fps", 120) && prefs->recommendedBitrateKbps() == 440000 &&
                      prefs->bitrateForCodec(true) == 220000,
                  "changing FPS refreshes the recommendation and keeps the PyroWave target");
    ok &= require(prefs->setProperty("width", 3840) && prefs->setProperty("height", 2160) &&
                      prefs->recommendedBitrateKbps() == 600000 &&
                      prefs->bitrateForCodec(true) == 220000,
                  "changing resolution keeps the PyroWave target");
    ok &= require(prefs->setProperty("followScreenResolution", true) &&
                      prefs->setProperty("followScreenFps", true) &&
                      prefs->setProperty("streamResolutionScale", true) &&
                      prefs->setProperty("streamResolutionScaleRatio", 50) &&
                      prefs->recommendedBitrateKbps() == 440000 &&
                      prefs->bitrateForCodec(true) == 220000 &&
                      prefs->bitrateForCodec(false) == 42000,
                  "following the screen and scaling keep both bitrate profiles");
    prefs->setBitrateForCodec(true, 315000);
    ok &= require(prefs->setProperty("fps", 60) && prefs->bitrateKbps == 315000,
                  "manual bitrate survives FPS changes");
    prefs->setVideoCodecConfig(P::VCC_FORCE_HEVC);
    ok &= require(prefs->bitrateKbps == 42000, "legacy manual profile restored");
    prefs->setVideoCodecConfig(P::VCC_FORCE_AV1);
    ok &= require(prefs->bitrateKbps == 42000, "legacy codecs share the saved bitrate");
    prefs->setVideoCodecConfig(P::VCC_FORCE_PYROWAVE);
    ok &= require(prefs->bitrateKbps == 315000, "PyroWave manual profile restored");
    prefs->setBitrateForCodec(false, 51000);
    ok &= require(prefs->bitrateKbps == 315000,
                  "fallback adjustment does not change PyroWave profile");
    prefs->save();
    QSettings().setValue("pyrowaveautoadjustbitrate", true);
    prefs->reload();
    ok &= require(prefs->videoCodecConfig == P::VCC_FORCE_PYROWAVE && prefs->bitrateKbps == 315000,
                  "PyroWave selection and bitrate survive reload with the old automatic flag");
    prefs->setVideoCodecConfig(P::VCC_AUTO);
    ok &= require(prefs->bitrateKbps == 51000, "fallback legacy profile survives reload");
    ok &= require(!prefs->pyrowaveRequested() &&
                      prefs->recommendedFixedBitrate(1920, 1080, 60) == 20000,
                  "Automatic quality estimates use the conventional codec profile");
    prefs->applyQualityBitrate(32000);
    ok &= require(prefs->bitrateForCodec(false) == 32000 && prefs->bitrateForCodec(true) == 315000,
                  "Automatic quality settings leave the PyroWave profile alone");
    prefs->applyQualityBitrate(51000);
    qputenv("MOONLIGHT_ENABLE_PYROWAVE", "1");
    ok &= require(prefs->pyrowaveRequested(), "Automatic mode honors environment opt-in");
    ok &= require(prefs->bitrateForCodec(true) == 315000,
                  "environment opt-in uses saved PyroWave manual bitrate");
    ok &= require(prefs->bitrateForCodec(false) == 51000,
                  "environment fallback uses saved conventional manual bitrate");
    ok &= require(prefs->recommendedFixedBitrate(1920, 1080, 60) == 220000,
                  "explicit environment opt-in estimates the requested profile");
    prefs->applyQualityBitrate(120000);
    prefs->save();
    prefs->reload();
    ok &=
        require(prefs->videoCodecConfig == P::VCC_AUTO && prefs->bitrateForCodec(true) == 120000 &&
                    prefs->bitrateForCodec(false) == 51000,
                "explicit opt-in updates only the PyroWave bitrate and keeps AUTO");
    qunsetenv("MOONLIGHT_ENABLE_PYROWAVE");
    prefs->save();
    {
        QSettings settings;
        settings.setValue("videocfg", P::VCC_AUTO);
        settings.setValue("enablepyrowave", true);
        settings.setValue("width", 1920);
        settings.setValue("height", 1080);
        settings.setValue("bitrate", 350000);
        settings.setValue("autoadjustbitrate", true);
        settings.remove("pyrowavebitrate");
        settings.remove("pyrowaveautoadjustbitrate");
    }
    prefs->reload();
    ok &= require(prefs->videoCodecConfig == P::VCC_FORCE_PYROWAVE && prefs->bitrateKbps == 350000,
                  "old enabled preference and bitrate migrate");
    prefs->setVideoCodecConfig(P::VCC_AUTO);
    ok &= require(prefs->bitrateKbps == 20000,
                  "migration does not leak PyroWave bitrate into legacy profile");
    prefs->save();
    ok &= require(!QSettings().contains("enablepyrowave"), "legacy preference removed on save");
    ok &= require(!QSettings().value("autoadjustbitrate", true).toBool() &&
                      !QSettings().value("pyrowaveautoadjustbitrate", true).toBool(),
                  "older clients also keep the fixed bitrate after saving");

    ok &= require(prefs->pyrowaveColorOverridesCompatible(), "default colors are compatible");
    qputenv("COLOR_SPACE_OVERRIDE", QByteArray::number(COLORSPACE_REC_709));
    qputenv("COLOR_RANGE_OVERRIDE", QByteArray::number(COLOR_RANGE_FULL));
    ok &= require(prefs->pyrowaveColorOverridesCompatible(), "BT.709 full range is compatible");
    qputenv("COLOR_SPACE_OVERRIDE", QByteArray::number(COLORSPACE_REC_601));
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(), "BT.601 override is incompatible");
    qputenv("COLOR_SPACE_OVERRIDE", QByteArray::number(COLORSPACE_REC_709));
    qputenv("COLOR_RANGE_OVERRIDE", QByteArray::number(COLOR_RANGE_LIMITED));
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(),
                  "limited range override is incompatible");
    qputenv("COLOR_SPACE_OVERRIDE", "invalid");
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(),
                  "an invalid color space does not bypass a valid limited range restriction");
    qputenv("COLOR_RANGE_OVERRIDE", "invalid");
    ok &= require(prefs->pyrowaveColorOverridesCompatible(),
                  "non-numeric color overrides leave the defaults in effect");

    qunsetenv("COLOR_RANGE_OVERRIDE");
    qunsetenv("COLOR_SPACE_OVERRIDE");
    int compatibilityChanges = 0;
    const auto compatibilityConnection =
        QObject::connect(prefs, &StreamingPreferences::pyrowaveCompatibilityChanged,
                         [&compatibilityChanges]() { ++compatibilityChanges; });
    const QMetaProperty compatibility = prefs->metaObject()->property(
        prefs->metaObject()->indexOfProperty("pyrowaveColorOverridesCompatible"));
    ok &= require(compatibility.hasNotifySignal() && !compatibility.isConstant(),
                  "color compatibility updates when HDR settings change");
    prefs->hdrMode = StreamingPreferences::HDR_PQ;
    ok &= require(prefs->setProperty("enableHdr", true) && compatibilityChanges == 1,
                  "enabling HDR notifies the compatibility binding");
    ok &= require(prefs->pyrowaveColorOverridesCompatible(), "HDR10 defaults are compatible");
    qputenv("COLOR_SPACE_OVERRIDE", QByteArray::number(COLORSPACE_REC_709));
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(), "HDR rejects a BT.709 override");
    qputenv("COLOR_SPACE_OVERRIDE", QByteArray::number(COLORSPACE_REC_2020));
    ok &= require(prefs->pyrowaveColorOverridesCompatible(), "HDR10 accepts BT.2020 full range");
    ok &= require(prefs->setProperty("hdrMode", StreamingPreferences::HDR_HLG) &&
                      compatibilityChanges == 2,
                  "changing HDR mode notifies the compatibility binding");
    ok &= require(prefs->pyrowaveColorOverridesCompatible(), "HLG accepts BT.2020 full range");
    qputenv("COLOR_RANGE_OVERRIDE", QByteArray::number(COLOR_RANGE_LIMITED));
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(), "HDR rejects limited range");
    qunsetenv("COLOR_RANGE_OVERRIDE");
    prefs->hdrMode = static_cast<StreamingPreferences::HdrMode>(3);
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(), "unknown HDR modes are rejected");
    ok &= require(prefs->setProperty("enableHdr", false) && compatibilityChanges == 3,
                  "disabling HDR notifies the compatibility binding");
    ok &= require(!prefs->pyrowaveColorOverridesCompatible(), "SDR rejects a BT.2020 override");
    qunsetenv("COLOR_SPACE_OVERRIDE");
    ok &= require(prefs->pyrowaveColorOverridesCompatible(),
                  "a stale HDR mode does not block SDR with default colors");
    QObject::disconnect(compatibilityConnection);

    if (ok) {
        QTextStream(stdout) << "pyrowave_preferences=passed\n";
    }
    return ok ? 0 : 1;
}
