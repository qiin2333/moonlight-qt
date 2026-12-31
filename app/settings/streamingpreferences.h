#pragma once

#include <QObject>
#include <QRect>
#include <QQmlEngine>
#include <QString>
#include <optional>

class QSettings;

class StreamingPreferences : public QObject
{
    Q_OBJECT

public:
    static StreamingPreferences* get(QQmlEngine *qmlEngine = nullptr);

    Q_INVOKABLE static int
    getDefaultBitrate(int width, int height, int fps, bool yuv444);

    Q_INVOKABLE void save();
    void savePlaybackVolume(int percent);
    void savePerfStatsCompact();

    void reload();

    // Applies a process-local UI navigation override. save() keeps the user's
    // persisted value instead of writing this launch override back to disk.
    void setGamepadUiNavigationLaunchOverride(bool enabled);

    // Settings-page writes end the temporary override so explicit choices
    // persist like any other preference.
    bool gamepadUiNavigationEnabled() const { return enableGamepadUiNavigation; }
    void setGamepadUiNavigationEnabled(bool enabled);

    enum AudioConfig
    {
        AC_STEREO,
        AC_51_SURROUND,
        AC_71_SURROUND,
        AC_714_SURROUND
    };
    Q_ENUM(AudioConfig)

    enum SpatialAudioConfig
    {
        SAC_AUTO,
        SAC_DISABLED
    };
    Q_ENUM(SpatialAudioConfig)

    enum VideoCodecConfig
    {
        VCC_AUTO,
        VCC_FORCE_H264,
        VCC_FORCE_HEVC,
        VCC_FORCE_HEVC_HDR_DEPRECATED, // Kept for backwards compatibility
        VCC_FORCE_AV1,
        VCC_FORCE_PYROWAVE
    };
    Q_ENUM(VideoCodecConfig)

    static int getPyrowaveBitrate(int width, int height, int fps, bool hdr);
    int recommendedBitrateKbps() const;
    Q_INVOKABLE int recommendedBitrateForDisplayMode(int width, int height, int fps) const;
    Q_INVOKABLE int recommendedFixedBitrate(int width, int height, int fps) const
    {
        return pyrowaveRequested() ? getPyrowaveBitrate(width, height, fps, enableHdr)
                                   : getDefaultBitrate(width, height, fps, enableYUV444);
    }
    Q_INVOKABLE void applyQualityBitrate(int kbps)
    {
        // AUTO uses the conventional profile unless the user explicitly opts
        // in via MOONLIGHT_ENABLE_PYROWAVE. Never change codec selection here.
        setBitrateForCodec(pyrowaveRequested(), kbps);
    }
    Q_INVOKABLE static bool canFollowScreenResolution(const QSize& resolution,
                                                      const QSize& decoderLimit, int scalePercent);
    static QSize scaleStreamResolution(const QSize& resolution, int scalePercent);
    int streamResolutionScalePercent() const
    {
        return streamResolutionScale ? streamResolutionScaleRatio : 100;
    }
    QSize streamResolutionForLaunch() const
    {
        return cliResolutionOverride.value_or(QSize(width, height));
    }
    int streamFpsForLaunch() const { return cliFpsOverride.value_or(fps); }
    bool followsScreenResolutionForLaunch() const
    {
        return followScreenResolution && !cliResolutionOverride;
    }
    bool followsScreenFpsForLaunch() const { return followScreenFps && !cliFpsOverride; }
    VideoCodecConfig selectedVideoCodec() const { return videoCodecConfig; }
    void setVideoCodecConfig(VideoCodecConfig codec);
    VideoCodecConfig legacyVideoCodecConfig() const;
    bool pyrowaveRequested() const;
    int bitrateForCodec(bool pyrowave) const;
    void setBitrateForCodec(bool pyrowave, int kbps);
    void setBitrateLaunchOverride(int kbps);

    enum VideoDecoderSelection
    {
        VDS_AUTO,
        VDS_FORCE_HARDWARE,
        VDS_FORCE_SOFTWARE
    };
    Q_ENUM(VideoDecoderSelection)

    // Mac only (for now)
    enum RendererSelection
    {
        RS_PROBE_ONLY = -1, // Only valid for probing decoder properties
        RS_AUTO,
        RS_VULKAN,
        RS_METAL,
        RS_AVSBDL
    };
    Q_ENUM(RendererSelection)

    // Resolve requirements of the actual video format without modifying the
    // saved preferences. Conventional formats retain the caller's selection.
    static void resolveVideoPipeline(int videoFormat, VideoDecoderSelection& decoder,
                                     RendererSelection& renderer);

    enum WindowMode
    {
        WM_FULLSCREEN,
        WM_FULLSCREEN_DESKTOP,
        WM_WINDOWED
    };
    Q_ENUM(WindowMode)

    enum UIDisplayMode
    {
        UI_WINDOWED,
        UI_MAXIMIZED,
        UI_FULLSCREEN
    };
    Q_ENUM(UIDisplayMode)

    enum CloseAction
    {
        CA_ASK,
        CA_MINIMIZE_TO_TRAY,
        CA_EXIT
    };
    Q_ENUM(CloseAction)

    enum BackgroundSource
    {
        BGS_PHOTOGRAPHY,
        BGS_ANIME,
        BGS_API,
        BGS_LOCAL,
        BGS_NONE,
    };
    Q_ENUM(BackgroundSource)

    // New entries must go at the end of the enum
    // to avoid renumbering existing entries (which
    // would affect existing user preferences).
    enum Language
    {
        LANG_AUTO,
        LANG_EN,
        LANG_FR,
        LANG_ZH_CN,
        LANG_DE,
        LANG_NB_NO,
        LANG_RU,
        LANG_ES,
        LANG_JA,
        LANG_VI,
        LANG_TH,
        LANG_KO,
        LANG_HU,
        LANG_NL,
        LANG_SV,
        LANG_TR,
        LANG_UK,
        LANG_ZH_TW,
        LANG_PT,
        LANG_PT_BR,
        LANG_EL,
        LANG_IT,
        LANG_HI,
        LANG_PL,
        LANG_CS,
        LANG_HE,
        LANG_CKB,
        LANG_LT,
        LANG_ET,
        LANG_BG,
        LANG_EO,
        LANG_TA,
    };
    Q_ENUM(Language);
    static QString getSuffixFromLanguage(Language lang);

    enum CaptureSysKeysMode
    {
        CSK_OFF,
        CSK_FULLSCREEN,
        CSK_ALWAYS,
    };
    Q_ENUM(CaptureSysKeysMode);

    enum OverlayMenuPosition
    {
        OMP_DISABLED = 0,   // Do not show the overlay menu
        OMP_BUTTON = 1,     // Show a floating button on the streaming window
        OMP_TOP_EDGE = 2,   // Show from the top edge of the streaming window
        OMP_RIGHT_EDGE = 3, // Show on right edge
        OMP_LEFT_EDGE = 4,  // Show on left edge
    };
    Q_ENUM(OverlayMenuPosition);

    void setOverlayMenuPosition(OverlayMenuPosition position);

    BackgroundSource backgroundSource() const;
    void setBackgroundSource(BackgroundSource source);
    QString backgroundImageApi() const;
    void setBackgroundImageApi(const QString &apiUrl);
    QString backgroundImageLocalPath() const;
    void setBackgroundImageLocalPath(const QString &path);
    int backgroundOverlayOpacity() const;
    void setBackgroundOverlayOpacity(int opacity);
    bool backgroundSetupCompleted() const;
    void setBackgroundSetupCompleted(bool completed);
    Q_INVOKABLE void resetBackgroundConfiguration();

    enum HdrMode
    {
        HDR_PQ  = 1,   // HDR10/PQ (SMPTE ST 2084) - default
        HDR_HLG = 2,   // HLG (Hybrid Log-Gamma, ARIB STD-B67)
    };
    Q_ENUM(HdrMode);

    enum HdrBrightnessMode
    {
        HBM_HOST_DEFAULT = 0,
        HBM_AUTO = 1,
        HBM_MANUAL = 2,
    };
    Q_ENUM(HdrBrightnessMode);

    enum DualSenseHapticsMode
    {
        DSHM_PHYSICAL = 0,
        DSHM_EMULATED = 1,
    };
    Q_ENUM(DualSenseHapticsMode);

    enum GamepadQuitCombo
    {
        GQC_DEFAULT = 0,        // Start + Select + L1 + R1 (original)
        GQC_SELECT_L1_R1_X = 1, // Deprecated: same combo as the stats overlay toggle; migrated to
                                // GQC_SELECT_L1_R1_Y on load
        GQC_SELECT_L1_R1_Y = 2, // Select + L1 + R1 + Y
        GQC_START_L1_R1_A = 3,  // Start + L1 + R1 + A (avoids Select conflict)
        GQC_START_L1_R1_B = 4,  // Start + L1 + R1 + B (avoids Select conflict)
        GQC_L1_R1_X_Y = 5,      // L1 + R1 + X + Y (no Select/Start at all)
        GQC_L1_R1_A_B = 6,      // L1 + R1 + A + B (no Select/Start at all)
    };
    Q_ENUM(GamepadQuitCombo);

    enum ScreenCombinationMode
    {
        SCM_FOLLOW_HOST = -1,
        SCM_NO_OPERATION = 0,
        SCM_ENSURE_ACTIVE = 1,
        SCM_ENSURE_PRIMARY = 2,
        SCM_ENSURE_ONLY_DISPLAY = 3,
        SCM_ENSURE_SECONDARY = 4,
    };
    Q_ENUM(ScreenCombinationMode);

    Q_PROPERTY(int width MEMBER width NOTIFY displayModeChanged)
    Q_PROPERTY(int height MEMBER height NOTIFY displayModeChanged)
    Q_PROPERTY(int fps MEMBER fps NOTIFY displayModeChanged)
    Q_PROPERTY(bool followScreenResolution MEMBER followScreenResolution NOTIFY displayModeChanged)
    Q_PROPERTY(bool followScreenFps MEMBER followScreenFps NOTIFY displayModeChanged)
    Q_PROPERTY(
        QStringList resolutionPresets MEMBER resolutionPresets NOTIFY resolutionPresetsChanged)
    Q_PROPERTY(QStringList frameRatePresets MEMBER frameRatePresets NOTIFY frameRatePresetsChanged)
    Q_PROPERTY(int bitrateKbps MEMBER bitrateKbps NOTIFY bitrateChanged)
    Q_PROPERTY(int fecPercentage MEMBER fecPercentage NOTIFY fecChanged)
    Q_PROPERTY(int fixedFecPercentage MEMBER fixedFecPercentage NOTIFY fixedFecChanged)
    Q_PROPERTY(bool enableSunshineAbr MEMBER enableSunshineAbr NOTIFY enableSunshineAbrChanged)
    Q_PROPERTY(bool ignoreAspectRatio MEMBER ignoreAspectRatio NOTIFY ignoreAspectRatioChanged)
    Q_PROPERTY(bool enableVsync MEMBER enableVsync NOTIFY enableVsyncChanged)
    Q_PROPERTY(bool gameOptimizations MEMBER gameOptimizations NOTIFY gameOptimizationsChanged)
    Q_PROPERTY(bool playAudioOnHost MEMBER playAudioOnHost NOTIFY playAudioOnHostChanged)
    Q_PROPERTY(bool multiController MEMBER multiController NOTIFY multiControllerChanged)
    Q_PROPERTY(bool disableAwdl MEMBER disableAwdl NOTIFY disableAwdlChanged)
    Q_PROPERTY(bool enableMdns MEMBER enableMdns NOTIFY enableMdnsChanged)
    Q_PROPERTY(bool quitAppAfter MEMBER quitAppAfter NOTIFY quitAppAfterChanged)
    enum MouseMode
    {
        MM_RELATIVE = 0,
        MM_ABSOLUTE_VIDEO = 1,
        MM_ABSOLUTE_LOCAL = 2,
    };
    Q_ENUM(MouseMode)

    enum PointerRegionLockMode
    {
        PRL_AUTO = 0,
        PRL_OFF = 1,
        PRL_ALWAYS = 2,
    };
    Q_ENUM(PointerRegionLockMode)

    Q_PROPERTY(MouseMode mouseMode READ getMouseMode WRITE setMouseMode NOTIFY mouseModeChanged)
    Q_PROPERTY(PointerRegionLockMode pointerRegionLockMode MEMBER pointerRegionLockMode NOTIFY
                   pointerRegionLockModeChanged)
    Q_PROPERTY(bool absoluteTouchMode MEMBER absoluteTouchMode NOTIFY absoluteTouchModeChanged)
    Q_PROPERTY(bool enableNativeTouchpad MEMBER enableNativeTouchpad NOTIFY enableNativeTouchpadChanged)
    Q_PROPERTY(DualSenseHapticsMode dualSenseHapticsMode MEMBER dualSenseHapticsMode NOTIFY dualSenseHapticsModeChanged)
    Q_PROPERTY(int dualSenseBtHapticsGain MEMBER dualSenseBtHapticsGain NOTIFY
                   dualSenseBtHapticsGainChanged)
    Q_PROPERTY(bool framePacing MEMBER framePacing NOTIFY framePacingChanged)
    Q_PROPERTY(bool videoEnhancement MEMBER videoEnhancement NOTIFY videoEnhancementChanged)
    Q_PROPERTY(bool streamResolutionScale MEMBER streamResolutionScale NOTIFY streamResolutionScaleChanged)
    Q_PROPERTY(int streamResolutionScaleRatio MEMBER streamResolutionScaleRatio NOTIFY streamResolutionScaleRatioChanged)
    Q_PROPERTY(bool remoteResolution MEMBER remoteResolution NOTIFY remoteResolutionChanged)
    Q_PROPERTY(int remoteResolutionWidth MEMBER remoteResolutionWidth NOTIFY remoteResolutionWidthChanged)
    Q_PROPERTY(int remoteResolutionHeight MEMBER remoteResolutionHeight NOTIFY remoteResolutionHeightChanged)
    Q_PROPERTY(bool remoteFps MEMBER remoteFps NOTIFY remoteFpsChanged)
    Q_PROPERTY(int remoteFpsRate MEMBER remoteFpsRate NOTIFY remoteFpsRateChanged)
    Q_PROPERTY(bool connectionWarnings MEMBER connectionWarnings NOTIFY connectionWarningsChanged)
    Q_PROPERTY(bool configurationWarnings MEMBER configurationWarnings NOTIFY configurationWarningsChanged)
    Q_PROPERTY(bool richPresence MEMBER richPresence NOTIFY richPresenceChanged)
    Q_PROPERTY(bool gamepadMouse MEMBER gamepadMouse NOTIFY gamepadMouseChanged)
    Q_PROPERTY(int gamepadDeadzone MEMBER gamepadDeadzone NOTIFY gamepadDeadzoneChanged)
    Q_PROPERTY(bool detectNetworkBlocking MEMBER detectNetworkBlocking NOTIFY detectNetworkBlockingChanged)
    Q_PROPERTY(bool showPerformanceOverlay MEMBER showPerformanceOverlay NOTIFY showPerformanceOverlayChanged)
    Q_PROPERTY(bool perfStatsCompact MEMBER perfStatsCompact NOTIFY perfStatsCompactChanged)
    // 统计条语言，与客户端语言分开设置："auto" 跟随客户端，否则为目录里的语言代码。
    // 老版本的性能监控固定是精简英文，老用户可以在这里切回去。
    Q_PROPERTY(QString perfStatsLanguage MEMBER perfStatsLanguage NOTIFY perfStatsLanguageChanged)
    Q_PROPERTY(QString perfStatsAnchor MEMBER perfStatsAnchor NOTIFY perfStatsAnchorChanged)
    Q_PROPERTY(QString perfStatsLayout MEMBER perfStatsLayout NOTIFY perfStatsLayoutChanged)
    Q_PROPERTY(QString perfStatsOrder MEMBER perfStatsOrder NOTIFY perfStatsOrderChanged)
    Q_PROPERTY(QString perfStatsHidden MEMBER perfStatsHidden NOTIFY perfStatsHiddenChanged)
    Q_PROPERTY(QString perfStatsNames MEMBER perfStatsNames NOTIFY perfStatsNamesChanged)
    Q_PROPERTY(AudioConfig audioConfig MEMBER audioConfig NOTIFY audioConfigChanged)
    Q_PROPERTY(SpatialAudioConfig spatialAudioConfig MEMBER spatialAudioConfig NOTIFY
                   spatialAudioConfigChanged)
    Q_PROPERTY(
        bool spatialHeadTracking MEMBER spatialHeadTracking NOTIFY spatialHeadTrackingChanged)
    Q_PROPERTY(VideoCodecConfig videoCodecConfig READ selectedVideoCodec WRITE setVideoCodecConfig
                   NOTIFY videoCodecConfigChanged)
    Q_PROPERTY(
        int recommendedBitrateKbps READ recommendedBitrateKbps NOTIFY recommendedBitrateChanged)
    Q_PROPERTY(bool pyrowaveAvailable READ pyrowaveAvailable CONSTANT)
    Q_PROPERTY(bool pyrowaveForcedByEnvironment READ pyrowaveForcedByEnvironment CONSTANT)
    Q_PROPERTY(bool pyrowaveColorOverridesCompatible READ pyrowaveColorOverridesCompatible NOTIFY
                   pyrowaveCompatibilityChanged)
    Q_PROPERTY(bool enableHdr MEMBER enableHdr NOTIFY enableHdrChanged)
    Q_PROPERTY(HdrMode hdrMode MEMBER hdrMode NOTIFY hdrModeChanged)
    Q_PROPERTY(HdrBrightnessMode hdrBrightnessMode MEMBER hdrBrightnessMode NOTIFY hdrBrightnessModeChanged)
    Q_PROPERTY(double hdrMaxBrightness MEMBER hdrMaxBrightness NOTIFY hdrBrightnessValuesChanged)
    Q_PROPERTY(double hdrMinBrightness MEMBER hdrMinBrightness NOTIFY hdrBrightnessValuesChanged)
    Q_PROPERTY(double hdrMaxAverageBrightness MEMBER hdrMaxAverageBrightness NOTIFY hdrBrightnessValuesChanged)
    Q_PROPERTY(bool enableYUV444 MEMBER enableYUV444 NOTIFY enableYUV444Changed)
    Q_PROPERTY(VideoDecoderSelection videoDecoderSelection MEMBER videoDecoderSelection NOTIFY videoDecoderSelectionChanged)
    Q_PROPERTY(RendererSelection rendererSelection MEMBER rendererSelection NOTIFY rendererSelectionChanged)
    Q_PROPERTY(WindowMode windowMode MEMBER windowMode NOTIFY windowModeChanged)
    Q_PROPERTY(WindowMode recommendedFullScreenMode MEMBER recommendedFullScreenMode CONSTANT)
    Q_PROPERTY(UIDisplayMode uiDisplayMode MEMBER uiDisplayMode NOTIFY uiDisplayModeChanged)
    Q_PROPERTY(CloseAction closeAction MEMBER closeAction NOTIFY closeActionChanged)
    Q_PROPERTY(bool rememberWindowPosition MEMBER rememberWindowPosition NOTIFY rememberWindowPositionChanged)
    Q_PROPERTY(BackgroundSource backgroundSource READ backgroundSource WRITE setBackgroundSource NOTIFY backgroundConfigurationChanged)
    Q_PROPERTY(QString backgroundImageApi READ backgroundImageApi WRITE setBackgroundImageApi NOTIFY backgroundConfigurationChanged)
    Q_PROPERTY(QString backgroundImageLocalPath READ backgroundImageLocalPath WRITE setBackgroundImageLocalPath NOTIFY backgroundConfigurationChanged)
    Q_PROPERTY(int backgroundOverlayOpacity READ backgroundOverlayOpacity WRITE setBackgroundOverlayOpacity NOTIFY backgroundOverlayOpacityChanged)
    Q_PROPERTY(bool backgroundSetupCompleted READ backgroundSetupCompleted WRITE setBackgroundSetupCompleted NOTIFY backgroundSetupCompletedChanged)
    Q_PROPERTY(bool swapMouseButtons MEMBER swapMouseButtons NOTIFY mouseButtonsChanged)
    Q_PROPERTY(bool swapWinAltKeys MEMBER swapWinAltKeys NOTIFY swapWinAltKeysChanged)
    Q_PROPERTY(bool muteOnFocusLoss MEMBER muteOnFocusLoss NOTIFY muteOnFocusLossChanged)
    Q_PROPERTY(int packetSize MEMBER packetSize NOTIFY packetSizeChanged)
    Q_PROPERTY(bool backgroundGamepad MEMBER backgroundGamepad NOTIFY backgroundGamepadChanged)
    Q_PROPERTY(bool enableGamepadUiNavigation READ gamepadUiNavigationEnabled WRITE
                   setGamepadUiNavigationEnabled NOTIFY enableGamepadUiNavigationChanged)
    Q_PROPERTY(GamepadQuitCombo gamepadQuitCombo MEMBER gamepadQuitCombo NOTIFY gamepadQuitComboChanged)
    Q_PROPERTY(bool reverseScrollDirection MEMBER reverseScrollDirection NOTIFY reverseScrollDirectionChanged)
    Q_PROPERTY(bool swapFaceButtons MEMBER swapFaceButtons NOTIFY swapFaceButtonsChanged)
    Q_PROPERTY(bool keepAwake MEMBER keepAwake NOTIFY keepAwakeChanged)
    Q_PROPERTY(CaptureSysKeysMode captureSysKeysMode MEMBER captureSysKeysMode NOTIFY captureSysKeysModeChanged)
    Q_PROPERTY(Language language MEMBER language NOTIFY languageChanged)
    Q_PROPERTY(ScreenCombinationMode screenCombinationMode MEMBER screenCombinationMode NOTIFY screenCombinationModeChanged)
    Q_PROPERTY(bool enableMicrophone MEMBER enableMicrophone NOTIFY enableMicrophoneChanged)
    Q_PROPERTY(OverlayMenuPosition overlayMenuPosition MEMBER overlayMenuPosition NOTIFY overlayMenuPositionChanged)
    Q_PROPERTY(bool autoUpdateCheck MEMBER autoUpdateCheck NOTIFY autoUpdateCheckChanged)
    Q_PROPERTY(bool usbForwardingEnabled MEMBER usbForwardingEnabled NOTIFY usbForwardingEnabledChanged)
    Q_PROPERTY(QStringList usbForwardingBoundDevices READ usbForwardingBoundDevices WRITE setUsbForwardingBoundDevices NOTIFY usbForwardingBoundDevicesChanged)
    // macOS only: when false, files copied on the host are not downloaded to
    // this client. Text/image clipboard sync is unaffected.
    Q_PROPERTY(bool fileClipboardSyncEnabled MEMBER fileClipboardSyncEnabled NOTIFY
                   fileClipboardSyncChanged)

    Q_INVOKABLE bool retranslate();

    QStringList usbForwardingBoundDevices() const { return m_UsbForwardingBoundDevices; }
    void setUsbForwardingBoundDevices(const QStringList& devices);

    // Directly accessible members for preferences
    int width;
    int height;
    int fps;
    bool followScreenResolution;
    bool followScreenFps;
    QStringList resolutionPresets;
    QStringList frameRatePresets;
    std::optional<QSize> cliResolutionOverride;
    std::optional<int> cliFpsOverride;
    int bitrateKbps;
    int fecPercentage;
    int fixedFecPercentage;
    bool enableSunshineAbr;
    bool ignoreAspectRatio;
    bool enableVsync;
    bool gameOptimizations;
    bool playAudioOnHost;
    bool multiController;
    bool disableAwdl = false;
    bool enableMdns;
    bool quitAppAfter;
    MouseMode mouseMode;
    bool mouseModeShortcutHintShown;
    PointerRegionLockMode pointerRegionLockMode;
    MouseMode getMouseMode() const { return mouseMode; }
    void setMouseMode(MouseMode mode);
    void setMouseModeLaunchOverride(MouseMode mode);
    void setMouseModeShortcutHintShown(bool shown);
    static MouseMode loadMouseMode(const QSettings& settings);
    static void saveMouseMode(QSettings& settings, MouseMode mode);
    static bool loadMouseModeShortcutHintShown(const QSettings& settings);
    static void saveMouseModeShortcutHintShown(QSettings& settings, bool shown);
    static bool isAbsoluteMouseMode(MouseMode mode) { return mode != MM_RELATIVE; }
    static MouseMode toggleMouseInputMode(MouseMode mode, MouseMode& lastAbsoluteMode);
    static MouseMode toggleMouseCursorMode(MouseMode mode);
    static bool showHostCursorLocally(MouseMode mode, bool hostSupportsCursor,
                                      bool hostCursorVisible);
    static bool shouldLockPointerRegion(MouseMode mode, PointerRegionLockMode lockMode,
                                        bool defaultFullscreenLock);
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    Q_PROPERTY(
        bool macKeyMappingEnabled MEMBER macKeyMappingEnabled NOTIFY macKeyMappingEnabledChanged)
    bool macKeyMappingEnabled;
    Q_PROPERTY(QString macWindowsKeys MEMBER macWindowsKeys NOTIFY macWindowsKeysChanged)
    QString macWindowsKeys;
    static QString defaultMacWindowsKeys() { return QStringLiteral("CWABD"); }
#endif
    bool absoluteTouchMode;
    bool enableNativeTouchpad;
    DualSenseHapticsMode dualSenseHapticsMode;
    // Gain in percent (50-400) for physical haptics on a Bluetooth DualSense,
    // applied when the PCM is reduced to the controller's 8-bit samples.
    int dualSenseBtHapticsGain;
    bool framePacing;
    bool videoEnhancement;
    bool streamResolutionScale;
    int streamResolutionScaleRatio;
    bool remoteResolution;
    int remoteResolutionWidth;
    int remoteResolutionHeight;
    bool remoteFps;
    int remoteFpsRate;
    bool connectionWarnings;
    bool configurationWarnings;
    bool richPresence;
    bool gamepadMouse;
    bool detectNetworkBlocking;
    bool showPerformanceOverlay;
    bool perfStatsCompact;
    QString perfStatsLanguage;
    QString perfStatsAnchor;
    QString perfStatsLayout;
    QString perfStatsOrder;
    QString perfStatsHidden;
    QString perfStatsNames;
    bool swapMouseButtons;
    bool swapWinAltKeys;
    bool muteOnFocusLoss;
    int playbackVolume;
    bool backgroundGamepad;
    bool enableGamepadUiNavigation;
    GamepadQuitCombo gamepadQuitCombo;

    // Stick deadzone in percent (0-30); 0 passes stick input through unmodified
    int gamepadDeadzone;
    bool reverseScrollDirection;
    bool swapFaceButtons;
    bool keepAwake;
    int packetSize;
    AudioConfig audioConfig;
    SpatialAudioConfig spatialAudioConfig;
    bool spatialHeadTracking;
    VideoCodecConfig videoCodecConfig;
    bool pyrowaveAvailable() const;
    bool pyrowaveForcedByEnvironment() const;
    bool pyrowaveColorOverridesCompatible() const;
    bool enableHdr;
    HdrMode hdrMode;
    HdrBrightnessMode hdrBrightnessMode;
    double hdrMaxBrightness;
    double hdrMinBrightness;
    double hdrMaxAverageBrightness;
    bool enableYUV444;
    VideoDecoderSelection videoDecoderSelection;
    WindowMode windowMode;
    WindowMode recommendedFullScreenMode;
    UIDisplayMode uiDisplayMode;
    CloseAction closeAction;
    bool rememberWindowPosition;
    Language language;
    CaptureSysKeysMode captureSysKeysMode;
    ScreenCombinationMode screenCombinationMode;
    bool enableMicrophone;
    OverlayMenuPosition overlayMenuPosition;
    bool autoUpdateCheck;
    bool usbForwardingEnabled;
    bool fileClipboardSyncEnabled;
    RendererSelection rendererSelection;

signals:
    void displayModeChanged();
    void resolutionPresetsChanged();
    void frameRatePresetsChanged();
    void bitrateChanged();
    void fecChanged();
    void fixedFecChanged();
    void enableSunshineAbrChanged();
    void ignoreAspectRatioChanged();
    void enableVsyncChanged();
    void gameOptimizationsChanged();
    void playAudioOnHostChanged();
    void multiControllerChanged();
    void unsupportedFpsChanged();
    void disableAwdlChanged();
    void enableMdnsChanged();
    void quitAppAfterChanged();
    void mouseModeChanged();
    void pointerRegionLockModeChanged();
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    void macKeyMappingEnabledChanged();
    void macWindowsKeysChanged();
#endif
    void absoluteTouchModeChanged();
    void enableNativeTouchpadChanged();
    void dualSenseHapticsModeChanged();
    void dualSenseBtHapticsGainChanged();
    void audioConfigChanged();
    void spatialAudioConfigChanged();
    void spatialHeadTrackingChanged();
    void videoCodecConfigChanged();
    void recommendedBitrateChanged();
    void pyrowaveCompatibilityChanged();
    void enableHdrChanged();
    void hdrModeChanged();
    void hdrBrightnessModeChanged();
    void hdrBrightnessValuesChanged();
    void enableYUV444Changed();
    void videoDecoderSelectionChanged();
    void uiDisplayModeChanged();
    void closeActionChanged();
    void rememberWindowPositionChanged();
    void backgroundConfigurationChanged();
    void backgroundOverlayOpacityChanged();
    void backgroundSetupCompletedChanged();
    void windowModeChanged();
    void framePacingChanged();
    void videoEnhancementChanged();
    void streamResolutionScaleChanged();
    void streamResolutionScaleRatioChanged();
    void remoteResolutionChanged();
    void remoteResolutionWidthChanged();
    void remoteResolutionHeightChanged();
    void remoteFpsChanged();
    void remoteFpsRateChanged();
    void connectionWarningsChanged();
    void configurationWarningsChanged();
    void richPresenceChanged();
    void gamepadMouseChanged();
    void detectNetworkBlockingChanged();
    void showPerformanceOverlayChanged();
    void perfStatsCompactChanged();
    void perfStatsLanguageChanged();
    void perfStatsAnchorChanged();
    void perfStatsLayoutChanged();
    void perfStatsOrderChanged();
    void perfStatsHiddenChanged();
    void perfStatsNamesChanged();
    void mouseButtonsChanged();
    void swapWinAltKeysChanged();
    void muteOnFocusLossChanged();
    void packetSizeChanged();
    void backgroundGamepadChanged();
    void enableGamepadUiNavigationChanged();
    void gamepadQuitComboChanged();
    void gamepadDeadzoneChanged();
    void reverseScrollDirectionChanged();
    void swapFaceButtonsChanged();
    void captureSysKeysModeChanged();
    void keepAwakeChanged();
    void languageChanged();
    void screenCombinationModeChanged();
    void enableMicrophoneChanged();
    void overlayMenuPositionChanged();
    void autoUpdateCheckChanged();
    void usbForwardingEnabledChanged();
    void usbForwardingBoundDevicesChanged();
    void fileClipboardSyncChanged();
    void rendererSelectionChanged();

private:
    explicit StreamingPreferences(QQmlEngine *qmlEngine);

    int calculateRecommendedBitrate(int width, int height, int fps, bool pyrowave) const;
    std::optional<int> m_BitrateLaunchOverride;

    // bitrateKbps holds the active profile. Keep the inactive family separate.
    int m_LegacyBitrateKbps = 0;
    int m_PyrowaveBitrateKbps = 0;

    QStringList m_UsbForwardingBoundDevices;

    BackgroundSource m_BackgroundSource;
    QString m_BackgroundImageApi;
    QString m_BackgroundImageLocalPath;
    int m_BackgroundOverlayOpacity;
    bool m_BackgroundSetupCompleted;

    QQmlEngine* m_QmlEngine;
    bool m_HasGamepadUiNavigationLaunchOverride;
    bool m_PersistedGamepadUiNavigation;
    bool m_HasMouseModeLaunchOverride = false;
    MouseMode m_PersistedMouseMode = MM_RELATIVE;
};

