#pragma once

#include <QObject>
#include <QByteArray>
#include <QHash>
#include <QStringList>

#include <cstdint>

class QSocketNotifier;

struct wl_display;
struct wl_registry;
struct wl_seat;
struct wl_event_queue;
struct ext_data_control_manager_v1;
struct ext_data_control_device_v1;
struct ext_data_control_source_v1;
struct ext_data_control_offer_v1;

class QMimeData;
class QImage;
struct SourcePayload;
struct WaylandExtDataControlAccess;

// Wayland clipboard access through ext_data_control_v1 for compositors that do
// not expose the zwlr_data_control protocol Qt knows (KDE Plasma 6.8 KWin, for
// example). Qt's QClipboard is backed by wl_data_device, which only lets the
// focused client read or write the selection, so a windowless helper sees an
// empty clipboard there and its writes go nowhere. The ext_data_control protocol
// is the compositor's clipboard-manager interface: it reports every selection
// change and lets the client install a selection regardless of focus.
//
// Qt does not implement this protocol, so this class binds it directly on Qt's
// wl_display through a private event queue. Qt keeps dispatching the queue from
// its own event loop, so no second thread or event loop is needed.
//
// All members run on the GUI thread. The engine's worker thread only ever sees
// the QMimeData snapshots this class produces.
class WaylandExtDataControl : public QObject
{
    Q_OBJECT

public:
    // Returns nullptr unless the registry offers ext_data_control_manager_v1 and
    // does NOT offer zwlr_data_control_manager_v1 (Qt already handles that one).
    // Never returns an object on X11, offscreen, or a plain wl_data_device compositor.
    static WaylandExtDataControl* createIfNeeded(QObject* parent);

    // Same as createIfNeeded() but for a caller that already owns a wl_display
    // (tests, or a future in-process user). Takes no ownership of the display.
    static WaylandExtDataControl* createForDisplay(wl_display* display, QObject* parent);

    ~WaylandExtDataControl() override;

    // True when this backend owns the clipboard (the compositor accepted the
    // data device). QClipboard must be bypassed in that case.
    bool active() const { return m_Device != nullptr; }

    // Detached snapshot of the current selection, or nullptr when empty. The
    // caller owns the result. Only the MIME types the sync engine consumes are
    // materialized, mirroring ClipboardBridge::cloneClipboard().
    QMimeData* cloneSelection();

    // File-reference check without materializing data, for the inbound guard.
    bool hasFileReferences();

    // Install a selection built from text, image and optional raw PNG bytes.
    // Returns false when the compositor rejected it or the payload is too large.
    bool setSelection(const QString& text, const QImage& image, const QByteArray& pngBytes);

signals:
    // The compositor reported a new selection. Emitted after the offered MIME
    // types are known, before any data is read.
    void selectionChanged();

private:
    explicit WaylandExtDataControl(QObject* parent);

    // The static Wayland listeners need to reach the private handlers. They
    // live in the .cpp and are routed through this struct.
    friend struct WaylandExtDataControlAccess;

    bool initialize(wl_display* display);
    void shutdown();

    // Dispatch our private queue whenever the display becomes readable.
    // Qt only pumps its own default queue, so this backend must drive its own.
    void onDisplayReadable();

    // Registry and device listeners (invoked from the static trampolines in
    // the .cpp through WaylandExtDataControlAccess).
    void onGlobal(uint32_t name, const QString& interface, uint32_t version);
    void onDataOffer(ext_data_control_offer_v1* offer);
    void onSelection(ext_data_control_offer_v1* offer);
    void onFinished();
    void onSourceCancelled(ext_data_control_source_v1* source);

    wl_display* m_Display = nullptr;
    wl_event_queue* m_Queue = nullptr;
    QSocketNotifier* m_Notifier = nullptr;
    wl_registry* m_Registry = nullptr;
    wl_seat* m_Seat = nullptr;
    ext_data_control_manager_v1* m_Manager = nullptr;
    ext_data_control_device_v1* m_Device = nullptr;

    // Current selection: MIME types it offers and the offer object to read from.
    ext_data_control_offer_v1* m_Offer = nullptr;
    ext_data_control_offer_v1* m_PendingOffer = nullptr;
    QStringList m_OfferedMimes;

    // Payload bound to each source we created, keyed by source proxy. Released
    // on cancelled, on replacement, or at shutdown.
    QHash<ext_data_control_source_v1*, SourcePayload*> m_Payloads;

    // Our own last write, kept so a cancelled source does not look like an
    // external change and the compositor does not reap the source early.
    ext_data_control_source_v1* m_OwnSource = nullptr;

    SourcePayload* payloadFor(ext_data_control_source_v1* source);

    quint32 m_ExtManagerName = 0;
    quint32 m_ExtManagerVersion = 0;
    quint32 m_SeatName = 0;
    quint32 m_SeatVersion = 0;
    bool m_HasZwlr = false;

    // The compositor echoes our own set_selection back as one or more fresh
    // data_offer + selection pairs. Reading such an offer would block on a
    // pipe nobody serves, so a selection whose MIME set equals what we last
    // wrote is treated as our own echo and dropped.
    QStringList m_OwnOfferedMimes;
};
