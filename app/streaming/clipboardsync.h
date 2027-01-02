#pragma once

#include <QObject>
#include <QByteArray>
#include <QHash>
#include <QElapsedTimer>
#include <QPair>
#include <QSet>
#include <QQueue>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <functional>
#include <memory>
#include <atomic>
#include <vector>

#include "filetransfer/virtualfilesource.h"

class LocalFileOffers;
class FileDropTransfer;
class QMimeData;

class QImage;
class QMimeData;
class QNetworkAccessManager;
class QNetworkReply;
class WaylandExtDataControl;
class QSslError;
class QTimer;
#ifdef Q_OS_MACOS
class QThread;
class FileOfferDownloader;
struct MaterializedFiles;
#endif

struct ClipboardSyncHostContext
{
    QString address;
    quint16 httpsPort = 0;
    QSslCertificate serverCertificate;
    QSslCertificate clientCertificate;
    QSslKey clientPrivateKey;
};

// Non-macOS helper builds route every QClipboard access through this
// bridge: Qt requires clipboard operations on the GUI thread there.
// Windows' QWindowsClipboard::setMimeData() calls OleSetClipboard() on the
// calling thread and fails with CO_E_NOTINITIALIZED otherwise, and the
// Linux X11/Wayland backends are GUI-thread bound as well. The bridge is
// constructed on the helper's GUI thread and stays there for its whole
// life; the engine thread reaches it through blocking queued calls and
// receives change notifications via clipboardDataChanged().
#ifndef Q_OS_MACOS
class ClipboardBridge : public QObject
{
    Q_OBJECT

public:
    explicit ClipboardBridge(QObject* parent = nullptr);

    // Forward QClipboard::dataChanged to clipboardDataChanged(). Called on
    // the GUI thread via a blocking queued invocation.
    void attachForwarding();
    void detachForwarding();

    // Deep-copied read-only snapshot of the current clipboard. The caller
    // owns the returned object and must release it with deleteLater(),
    // which is safe from any thread (the deferred delete is posted to the
    // object's own thread).
    QMimeData* cloneClipboard();

    // Checks file-reference formats on the GUI thread without copying the
    // clipboard. Only URL data may be materialized to distinguish local
    // files from remote URLs; arbitrary advertised formats are not fetched.
    bool hasFileReferences();

    // Apply inbound clipboard content. A null image writes text-only; an
    // empty text writes image-only; both set builds the compound flavor
    // set (text + image + raw image/png) used by applyCompound().
    bool writeClipboard(const QString& text, const QImage& image, const QByteArray& pngBytes);

#ifdef Q_OS_WIN
    // Put files the host copied on the clipboard; their contents are fetched
    // from `source` when a paste target reads them (virtualfileclipboard_win.h).
    bool writeVirtualFiles(std::vector<VirtualFiles::Entry> entries,
                           std::shared_ptr<VirtualFiles::Source> source);
    // Empty the clipboard if it still holds those files (the session ends).
    void clearVirtualFiles();
    // Whether the clipboard still holds the host files written above.
    bool ownsVirtualFiles();
#endif

signals:
    void clipboardDataChanged();

private:
#ifdef HAS_WAYLAND_EXT_DATA_CONTROL
    // Compositors that offer ext_data_control without the zwlr protocol Qt
    // knows (KDE Plasma 6.8). Owned by the bridge; null everywhere else.
    WaylandExtDataControl* m_ExtDataControl = nullptr;
    void attachExtDataControl();
#endif
    bool m_Forwarding = false;
};
#endif // !Q_OS_MACOS

// ClipboardSync owns the local clipboard state inside the clipboard helper
// process. It implements the v1 wire format (u8 version=1, u8 kind, u32
// token, u32 length, bytes payload, little-endian) used by the Limelight
// control packet 0x5508, but it does not talk to Limelight directly. The
// helper process reports outbound frames to the main process via IPC, and the
// main process forwards them through LiSendClipboardData().
//
// Supports kind=1 (UTF-8 text), kind=2 (PNG image), and kind=3 (REF JSON
// pointing to an out-of-band blob transferred over HTTPS via the Sunshine
// /api/v1/clipboard/blob endpoints) in both directions. Payloads above the
// 65 KB single-packet cap are switched to KIND_REF transparently.
// kind=4 (FILE_OFFER) is the JSON offer of files the host copied
// (fileoffer.h). On Windows the files go on the clipboard as virtual files
// whose contents are fetched from Sunshine only when pasted; elsewhere the
// offer is ignored. Local file copies are still never sent.
//
// Compound clipboard (v2, no wire-format change): a clipboard change that
// carries BOTH text and an image is emitted as two consecutive frames
// sharing a non-zero token, text frame first, image frame second. Peers
// that don't aggregate simply apply the frames in order and end up with
// the image — the exact v1 outcome — so no version negotiation is needed.
// Aggregating peers apply each frame as it arrives (zero added latency vs
// v1) and retain the text payload: when the image lands — inline or after
// its REF blob fetch — the clipboard is upgraded with one compound write
// carrying both flavors. Single-flavor changes keep the legacy token=0
// single frame. token=0 is never aggregated (the Qt client historically
// emitted it for every frame). Inside a burst the text frame is always
// inline (a burst text payload larger than the wire cap is dropped rather
// than deferred via REF, which would race the image frame onto the wire
// and flip legacy peers' final state to text); the image frame may still
// use KIND_REF.
//
// Echo suppression compares the complete current text/image snapshot. A previous
// clipboard value must not suppress a later intentional A -> B -> A change.
// Images are compared by decoded pixels to survive platform re-encoding.
//
// Threading:
//   * Construct on the helper GUI thread; the helper then moves the engine
//     to its clipboard-engine worker thread and every engine slot runs
//     there.
//   * On non-macOS platforms every QClipboard access is marshaled to the
//     GUI thread through ClipboardBridge; when the engine itself lives on
//     the GUI thread (the standalone regression harness) clipboard access
//     stays direct.
//   * On macOS QClipboard/NSPasteboard is accessed directly on the worker
//     thread (NSPasteboard is thread-safe; verified in #282) so a
//     contended pasteboard write cannot wedge the GUI thread.
//   * handleIncomingFrame() may be called from any thread. It queues the
//     payload onto the engine's thread via a queued metacall.
class ClipboardSync : public QObject
{
    Q_OBJECT

public:
    enum Kind : uint8_t
    {
        KIND_TEXT = 1,
        KIND_PNG = 2,
        KIND_REF = 3,
        KIND_FILE_OFFER = 4,
        // Host -> client: the host pastes files this client offered and asks
        // for one chunk (see FilePull in fileoffer.h).
        KIND_FILE_PULL = 5,
        // Client -> host: a clipboard offer was downloaded and published locally.
        // Token zero, payload is the 64 ASCII bytes of the host's offer id.
        KIND_FILE_RECEIVED = 6,
    };

    static constexpr uint8_t WIRE_VERSION = 1;
    static constexpr int     MAX_PAYLOAD  = 65535 - 10; // wire frame must fit u16 length
    // Encrypted control length also includes seq (4), GCM tag (16) and the
    // inner control header (4). Reserve those bytes for outbound inline frames.
    static constexpr int MAX_INLINE_PAYLOAD = MAX_PAYLOAD - 24;
    // Payload size at/above which we switch from inline KIND_TEXT/KIND_PNG to
    // out-of-band blob transfer (KIND_REF). Leaves headroom under the wire cap.
    static constexpr int     INLINE_THRESHOLD = 60000;
    // Mirrors the cross-client cap (64 MiB) shared with the Android and
    // HarmonyOS clients. The service-side blob store accepts up to this much.
    static constexpr qint64 MAX_BLOB_BYTES = 64LL * 1024 * 1024;
    // A file offer too long for one control message comes as a REF of this type.
    static constexpr const char* FILE_OFFER_MIME = "application/vnd.sunshine.file-offer+json";
    // Mirror the Android client's cap (32 Mpx) so a stray full-screen capture
    // doesn't try to PNG-encode a 100 MB bitmap and stall the GUI thread.
    static constexpr qint64  MAX_IMAGE_PIXELS = 32LL * 1024 * 1024;

    static constexpr bool shouldTransferOutOfBand(qint64 payloadBytes)
    {
        return payloadBytes >= INLINE_THRESHOLD;
    }

    // How long a burst's payloads are retained after their frames applied —
    // purely a memory bound; application is immediate on arrival (see class
    // comment).
    static constexpr int BURST_RETENTION_MS = 5000;
    static constexpr int MAX_PENDING_BURSTS = 32;

    // File copy/paste is not part of the clipboard sync protocol. File
    // clipboards must not leak their filename text or icon bitmaps; but
    // document/chat-app image copies also attach file references, so the
    // outbound path only skips a file clipboard when it is Finder-originated
    // or carries no transferable image. Inbound applies keep rejecting any
    // file clipboard to preserve a pending local file paste.
    static bool hasFileReferences(const QMimeData* mime);

    explicit ClipboardSync(const ClipboardSyncHostContext& hostContext = ClipboardSyncHostContext(),
                           QObject* parent = nullptr);
    ~ClipboardSync() override;

#ifdef Q_OS_WIN
    void fileDropCommand(quint32 generation, const QByteArray& command);
#endif
    void setHostContext(const ClipboardSyncHostContext& hostContext);

    // Gate for host -> client file clipboard sync (KIND_FILE_OFFER and the
    // file-offer REF blobs). Disabled by the macOS "Host Settings" toggle so
    // a host file copy does not immediately download onto this client; text,
    // image and other clipboard content keep syncing regardless. Defaults to
    // enabled. Call on the thread the engine lives on.
    void setFileClipboardSyncEnabled(bool enabled);
    bool fileClipboardSyncEnabled() const { return m_FileSyncEnabled; }

    // Start watching the local clipboard and accepting inbound payloads.
    // Must be called on the thread the engine lives on (moveToThread + a
    // functor invokeMethod targeting the engine, per the helper's usage).
    //
    // Threading trade-off, decided deliberately per platform: on macOS
    // QClipboard operations stay on the engine's worker thread even though
    // Qt's *supported* usage is GUI-thread-only — NSPasteboard itself is an
    // Apple thread-safe class, and worker-thread reads AND writes are
    // verified empirically on the shipping platform (macOS 26.6 / Qt 6.11);
    // the alternative (clipboard writes on the GUI thread) reintroduces the
    // outage where one blocked write wedged both sync directions. On
    // Windows and Linux the GUI-thread requirement is hard (OleSetClipboard
    // returns CO_E_NOTINITIALIZED off the GUI thread), so all clipboard
    // access there is marshaled through ClipboardBridge. Re-verify on major
    // Qt upgrades.
    void start();

    // Disconnect signals and stop processing both directions. The default
    // waits for GUI-thread bridge detachment; the destructor uses false when
    // the helper GUI event loop has already stopped during process teardown.
    void stop(bool waitForBridge = true);

    // Called from the control receive thread when the host pushes a 0x5508
    // payload. Buffer is only valid for the duration of the call; we copy.
    void handleIncomingFrame(const char* data, int length);

signals:
    // Emitted when local clipboard changes need to be sent to the host. The
    // owner decides how to deliver the frame, which lets the clipboard engine
    // run in a helper process without direct access to the Limelight session.
    void outboundFrame(QByteArray frame);
#ifdef Q_OS_WIN
    void fileDropStatus(quint32 generation, QByteArray status);
#endif

private slots:
#ifdef Q_OS_MACOS
    // QClipboard::dataChanged wrapper that keeps the native pasteboard
    // changeCount baseline in sync before processing the clipboard.
    void onMacClipboardDataChanged();
#endif

    // QClipboard::dataChanged -> emitted on GUI thread.
    void onLocalClipboardChanged();

#ifdef Q_OS_MACOS
    // macOS does not reliably emit QClipboard::dataChanged for external
    // pasteboard changes while the helper is a background accessory process.
    void pollPasteboardChangeCount();
#endif

    // Queued slot used by handleIncomingFrame() to deliver to GUI thread.
    void onIncomingFrame(QByteArray frame);

private:
    friend class ClipboardSyncTest;

    // Aggregation state for one inbound compound burst (frames sharing a
    // non-zero token). Frames are applied as they arrive; the retained text
    // lets the arriving image upgrade the clipboard to one compound write.
    struct BurstState
    {
        QByteArray textPayload;
        QByteArray pngPayload;
        bool haveText = false;
        bool havePng = false;
        QTimer* timer = nullptr;
    };

    bool encodeFrame(uint8_t kind, quint32 token, const QByteArray& payload, QByteArray& outFrame) const;
    bool decodeFrame(const QByteArray& frame,
                     uint8_t& outKind,
                     quint32& outToken,
                     QByteArray& outPayload) const;

    static uint64_t hashBytes(const QByteArray& bytes);
    static uint64_t hashImagePixels(const QImage& image);
    static bool decodeImage(const QByteArray& bytes, QImage& image, const char* format = nullptr);
    void rememberClipboard(const QByteArray& text, const QImage& image);
    void beginClipboardChange(quint32 token = 0);
    void readBlobReply(QNetworkReply* reply, qint64 limit,
                       const std::function<void(const QByteArray&, const QString&)>& onFetched);

    bool encodeImageAsPng(const QImage& image,
                          QByteArray& outPng,
                          const char* sourceDescription) const;
    void sendClipboardPng(const QByteArray& png,
                          const QString& sourceDescription,
                          quint32 token = 0);
    // Shared text outbound path for single-flavor changes (token 0) and the
    // text frame of a compound burst. Applies the size cap and
    // inline-vs-REF choice, then emits.
    void sendTextOutbound(const QByteArray& utf8, quint32 token);
    bool extractClipboardPng(const QMimeData* mime,
                             QByteArray& outPng,
                             QString* outSourceDescription = nullptr) const;
    bool tryExtractImageBytes(const QMimeData* mime, const QStringList& preferredFormats,
                              QByteArray& outPng, QString* outSourceDescription) const;
    bool tryExtractImageFromHtml(const QMimeData* mime,
                                 QByteArray& outPng,
                                 QString* outSourceDescription) const;

    // Out-of-band blob helpers. Both run on the GUI thread; the
    // QNetworkAccessManager event-loop callbacks land back on the GUI thread.
    bool buildBlobUrl(const QString& tail, QUrl& outUrl) const;
    QNetworkAccessManager* nam();
    void uploadAndSendRef(const QByteArray& payload, const QString& mime, quint32 token = 0);
    void fetchRefAndApply(const QString& id, const QString& mime, qint64 advertisedSize);
    void fetchBlob(const QString& id,
                   qint64 advertisedSize,
                   const std::function<void(const QByteArray&, const QString&)>& onFetched);
    bool hasProtectedLocalFiles(const QMimeData* mime) const;
    void applyInboundText(const QByteArray& payload);
    void applyInboundFileOffer(const QByteArray& payload);
    // Files copied here: offer them to the host, and serve its chunk requests.
    // Returns false when the clipboard holds no local files.
    static QStringList localFilePaths(const QMimeData* mime);
    bool isRepeatedFileCopy(const QStringList& paths) const;
    bool offerLocalFiles(const QStringList& paths);
    void serveFilePull(const QByteArray& payload);
    void applyInboundPng(const QByteArray& payload);

    // Compound burst aggregation (see class comment).
    quint32 nextToken();
    void handleBurstFrame(uint8_t kind, quint32 token, const QByteArray& payload);
    void burstFlavorResolved(quint32 token, uint8_t kind, const QByteArray& payload);
    void removeBurst(quint32 token);
    void applyCompound(const QByteArray& text, const QByteArray& png);

    ClipboardSyncHostContext m_HostContext;
    QNetworkAccessManager* m_Nam = nullptr;

    bool m_Active = false;
    bool m_FileSyncEnabled = true;
    bool m_HaveClipboardSnapshot = false;
    uint64_t m_LastTextHash = 0;
    uint64_t m_LastImageHash = 0;
    quint64 m_Revision = 0;
    quint32 m_CurrentToken = 0;
    quint32 m_OutgoingToken = 0;
    QByteArray m_LastOutboundRef;
    QElapsedTimer m_Clock;
    QQueue<QPair<quint32, qint64>> m_RetiredTokens;
    QSet<QNetworkReply*> m_BlobReplies;
    std::unique_ptr<LocalFileOffers> m_LocalFileOffers;
#ifdef Q_OS_WIN
    std::unique_ptr<FileDropTransfer> m_Drop;
#endif
    QStringList m_LastOfferedPaths;
    qint64 m_LastOfferedAtMs = -1;
    // Id of the last host file offer that parsed (logs and tests).
    QString m_LastInboundOfferId;
    QHash<quint32, BurstState> m_PendingBursts;
    quint32 m_NextToken = 1;

#ifndef Q_OS_MACOS
    // True when clipboard access must be marshaled to the GUI thread
    // through m_Bridge (engine on the helper's worker thread). When the
    // engine itself lives on the GUI thread — the standalone regression
    // harness — direct clipboard access is used instead.
    bool clipboardBridgeNeeded() const;
    QMimeData* clipboardBridgeClone();
    bool clipboardBridgeFileGuard(const char* context);
    // True while the clipboard holds host files this engine put there.
    bool hostFilesOnClipboard();
    void clipboardBridgeWrite(const QString& text, const QImage& image, const QByteArray& pngBytes);

    ClipboardBridge* m_Bridge = nullptr;
#endif

#ifdef Q_OS_MACOS
    std::shared_ptr<std::atomic_bool> m_MacFileCancel;
    std::shared_ptr<FileOfferDownloader> m_MacFileSource;
    std::shared_ptr<MaterializedFiles> m_MacFileResult;
    QThread* m_MacFileWorker = nullptr;
    QByteArray m_MacPendingFileOffer;
    int m_MacPendingChangeCount = -1;
    QByteArray m_HostFilePasteboardToken;
    QTimer* m_PasteboardPollTimer = nullptr;
    int m_LastPasteboardChangeCount = -1;
#endif
};
