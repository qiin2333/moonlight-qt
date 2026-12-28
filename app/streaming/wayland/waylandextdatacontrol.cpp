#include "waylandextdatacontrol.h"

#include "wayland-ext-data-control-client-protocol.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QSocketNotifier>
#include <QGuiApplication>
#include <QImage>
#include <QIODevice>
#include <QMimeData>
#include <QString>
#include <QStringList>

#include <QtGui/qguiapplication_platform.h>

#include <wayland-client.h>
#include <wayland-client-protocol.h>

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <unistd.h>

// Data served to the compositor for one selection we installed.
struct SourcePayload
{
    QByteArray text;
    QByteArray png;
};

// Static listeners need access to the private members they operate on.
// They are defined in this translation unit only.
struct WaylandExtDataControlAccess
{
    static void onGlobal(WaylandExtDataControl* self, uint32_t name, const QString& interface,
                         uint32_t version)
    {
        self->onGlobal(name, interface, version);
    }
    static void onDataOffer(WaylandExtDataControl* self, ext_data_control_offer_v1* offer)
    {
        self->onDataOffer(offer);
    }
    static void onSelection(WaylandExtDataControl* self, ext_data_control_offer_v1* offer)
    {
        self->onSelection(offer);
    }
    static void onFinished(WaylandExtDataControl* self) { self->onFinished(); }
    static void onSourceCancelled(WaylandExtDataControl* self, ext_data_control_source_v1* source)
    {
        self->onSourceCancelled(source);
    }
    static SourcePayload* payloadFor(WaylandExtDataControl* self,
                                     ext_data_control_source_v1* source)
    {
        return self->payloadFor(source);
    }
};

namespace {

bool isSyncMime(const QString& format)
{
    const QString lower = format.toLower();
    return lower.startsWith(QStringLiteral("text/plain")) ||
           lower.startsWith(QStringLiteral("text/html")) ||
           lower == QStringLiteral("text/uri-list") || lower.startsWith(QStringLiteral("image/")) ||
           lower == QStringLiteral("application/x-qt-image");
}

bool writeAll(int fd, const char* data, qsizetype size)
{
    while (size > 0) {
        const ssize_t written = ::write(fd, data, static_cast<size_t>(size));
        if (written < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return false;
        }
        data += written;
        size -= written;
    }
    return true;
}

// Upper bound on waiting for a clipboard provider to serve one MIME type.
constexpr int kReceiveTimeoutMs = 2000;

struct FdGuard
{
    int fd;
    ~FdGuard()
    {
        if (fd >= 0) {
            ::close(fd);
        }
    }
};

void sourceSend(void* data, ext_data_control_source_v1* source, const char* mime, int32_t fd)
{
    FdGuard guard{ fd };
    auto* self = static_cast<WaylandExtDataControl*>(data);
    if (self == nullptr || fd < 0) {
        return;
    }
    SourcePayload* payload = WaylandExtDataControlAccess::payloadFor(self, source);
    if (payload == nullptr) {
        return;
    }

    const QString requested = QString::fromUtf8(mime).toLower();
    QByteArray bytes;
    if (requested == QStringLiteral("image/png")) {
        bytes = payload->png;
    } else if (requested.startsWith(QStringLiteral("text/")) ||
               requested == QStringLiteral("utf8_string") ||
               requested == QStringLiteral("string") || requested == QStringLiteral("text")) {
        bytes = payload->text;
    }
    if (bytes.isEmpty()) {
        return;
    }
    writeAll(fd, bytes.constData(), bytes.size());
}

void sourceCancelled(void* data, ext_data_control_source_v1* source)
{
    // The userdata is the owning backend; see setSelection().
    WaylandExtDataControlAccess::onSourceCancelled(static_cast<WaylandExtDataControl*>(data),
                                                   source);
}

const ext_data_control_source_v1_listener kSourceListener = {
    sourceSend,
    sourceCancelled,
};

void offerOffer(void* data, ext_data_control_offer_v1* offer, const char* mime)
{
    Q_UNUSED(offer)
    auto* mimes = static_cast<QStringList*>(data);
    if (mimes != nullptr) {
        mimes->append(QString::fromUtf8(mime));
    }
}

const ext_data_control_offer_v1_listener kOfferListener = {
    offerOffer,
};

void deviceDataOffer(void* data, ext_data_control_device_v1* device,
                     ext_data_control_offer_v1* offer)
{
    Q_UNUSED(device)
    WaylandExtDataControlAccess::onDataOffer(static_cast<WaylandExtDataControl*>(data), offer);
}

void deviceSelection(void* data, ext_data_control_device_v1* device,
                     ext_data_control_offer_v1* offer)
{
    Q_UNUSED(device)
    WaylandExtDataControlAccess::onSelection(static_cast<WaylandExtDataControl*>(data), offer);
}

void deviceFinished(void* data, ext_data_control_device_v1* device)
{
    Q_UNUSED(device)
    WaylandExtDataControlAccess::onFinished(static_cast<WaylandExtDataControl*>(data));
}

void devicePrimarySelection(void* data, ext_data_control_device_v1* device,
                            ext_data_control_offer_v1* offer)
{
    Q_UNUSED(data)
    Q_UNUSED(device)
    // The sync engine only handles the regular clipboard.
    if (offer != nullptr) {
        ext_data_control_offer_v1_destroy(offer);
    }
}

const ext_data_control_device_v1_listener kDeviceListener = {
    deviceDataOffer,
    deviceSelection,
    deviceFinished,
    devicePrimarySelection,
};

void registryGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface,
                    uint32_t version)
{
    Q_UNUSED(registry)
    WaylandExtDataControlAccess::onGlobal(static_cast<WaylandExtDataControl*>(data), name,
                                          QString::fromUtf8(interface), version);
}

void registryGlobalRemove(void* data, wl_registry* registry, uint32_t name)
{
    Q_UNUSED(data)
    Q_UNUSED(registry)
    Q_UNUSED(name)
}

const wl_registry_listener kRegistryListener = {
    registryGlobal,
    registryGlobalRemove,
};

} // namespace

WaylandExtDataControl::WaylandExtDataControl(QObject* parent) : QObject(parent) {}

WaylandExtDataControl::~WaylandExtDataControl()
{
    shutdown();
}

WaylandExtDataControl* WaylandExtDataControl::createIfNeeded(QObject* parent)
{
    // Only the Wayland platform plugin exposes Qt's wl_display. On X11, offscreen
    // or any other platform the native interface is absent and this returns null.
    auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (app == nullptr) {
        return nullptr;
    }
    auto* wayland = app->nativeInterface<QNativeInterface::QWaylandApplication>();
    if (wayland == nullptr || wayland->display() == nullptr) {
        return nullptr;
    }

    return createForDisplay(wayland->display(), parent);
}

WaylandExtDataControl* WaylandExtDataControl::createForDisplay(wl_display* display, QObject* parent)
{
    auto* self = new WaylandExtDataControl(parent);
    if (!self->initialize(display)) {
        delete self;
        return nullptr;
    }
    return self;
}

bool WaylandExtDataControl::initialize(wl_display* display)
{
    m_Display = display;

    // A private queue keeps our events out of Qt's dispatch. Qt still flushes
    // and reads the display; we only dispatch what lands on this queue.
    m_Queue = wl_display_create_queue(display);
    if (m_Queue == nullptr) {
        return false;
    }

    m_Registry = wl_display_get_registry(display);
    if (m_Registry == nullptr) {
        return false;
    }
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(m_Registry), m_Queue);
    wl_registry_add_listener(m_Registry, &kRegistryListener, this);

    // A roundtrip on our own queue processes only our events, so Qt's handlers
    // are not re-entered. The globals we care about are recorded by onGlobal().
    if (wl_display_roundtrip_queue(m_Display, m_Queue) < 0) {
        return false;
    }

    // Qt already handles zwlr_data_control. Step aside so the two backends never
    // fight over one clipboard.
    if (m_HasZwlr || m_ExtManagerName == 0 || m_SeatName == 0) {
        return false;
    }

    m_Manager = static_cast<ext_data_control_manager_v1*>(wl_registry_bind(
        m_Registry, m_ExtManagerName, &ext_data_control_manager_v1_interface, m_ExtManagerVersion));
    m_Seat = static_cast<wl_seat*>(
        wl_registry_bind(m_Registry, m_SeatName, &wl_seat_interface, m_SeatVersion));
    if (m_Manager == nullptr || m_Seat == nullptr) {
        return false;
    }
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(m_Manager), m_Queue);
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(m_Seat), m_Queue);

    m_Device = ext_data_control_manager_v1_get_data_device(m_Manager, m_Seat);
    if (m_Device == nullptr) {
        return false;
    }
    ext_data_control_device_v1_add_listener(m_Device, &kDeviceListener, this);

    // The protocol sends the current selection right after binding.
    if (wl_display_roundtrip_queue(m_Display, m_Queue) < 0) {
        return false;
    }

    // Qt only dispatches its own default queue. Watch the display fd and
    // dispatch our private queue whenever the compositor sends us something.
    m_Notifier = new QSocketNotifier(wl_display_get_fd(m_Display), QSocketNotifier::Read, this);
    QObject::connect(m_Notifier, &QSocketNotifier::activated, this,
                     &WaylandExtDataControl::onDisplayReadable);
    return m_Device != nullptr;
}

void WaylandExtDataControl::onDisplayReadable()
{
    if (m_Display == nullptr || m_Queue == nullptr) {
        return;
    }
    // Dispatch only our queue. A negative result means a fatal connection
    // error; detach so the next clipboard access falls back to QClipboard.
    if (wl_display_dispatch_queue(m_Display, m_Queue) < 0) {
        if (m_Notifier != nullptr) {
            m_Notifier->setEnabled(false);
        }
        return;
    }
    wl_display_flush(m_Display);
}

void WaylandExtDataControl::shutdown()
{
    if (m_Notifier != nullptr) {
        m_Notifier->setEnabled(false);
        m_Notifier->deleteLater();
        m_Notifier = nullptr;
    }
    if (m_Offer != nullptr) {
        ext_data_control_offer_v1_destroy(m_Offer);
        m_Offer = nullptr;
    }
    if (m_PendingOffer != nullptr) {
        ext_data_control_offer_v1_destroy(m_PendingOffer);
        m_PendingOffer = nullptr;
    }
    if (m_Device != nullptr) {
        ext_data_control_device_v1_destroy(m_Device);
        m_Device = nullptr;
    }
    // Our own source is destroyed after the device; the compositor may still
    // hold a reference and will send cancelled before it is reaped.
    if (m_OwnSource != nullptr) {
        ext_data_control_source_v1_destroy(m_OwnSource);
        m_OwnSource = nullptr;
    }
    qDeleteAll(m_Payloads);
    m_Payloads.clear();
    if (m_Manager != nullptr) {
        ext_data_control_manager_v1_destroy(m_Manager);
        m_Manager = nullptr;
    }
    if (m_Seat != nullptr) {
        // wl_seat.release exists since version 5; older bindings must use the
        // plain destructor or the compositor reports an invalid request.
        if (m_SeatVersion >= 5) {
            wl_seat_release(m_Seat);
        } else {
            wl_seat_destroy(m_Seat);
        }
        m_Seat = nullptr;
    }
    if (m_Registry != nullptr) {
        wl_registry_destroy(m_Registry);
        m_Registry = nullptr;
    }
    if (m_Display != nullptr && m_Queue != nullptr) {
        wl_display_roundtrip_queue(m_Display, m_Queue);
    }
    if (m_Queue != nullptr) {
        wl_event_queue_destroy(m_Queue);
        m_Queue = nullptr;
    }
    m_Display = nullptr;
}

void WaylandExtDataControl::onGlobal(uint32_t name, const QString& interface, uint32_t version)
{
    if (interface == QStringLiteral("zwlr_data_control_manager_v1")) {
        m_HasZwlr = true;
        return;
    }
    if (interface == QStringLiteral("ext_data_control_manager_v1") && m_ExtManagerName == 0) {
        m_ExtManagerName = name;
        m_ExtManagerVersion = qMin<uint32_t>(version, 1u);
        return;
    }
    if (interface == QStringLiteral("wl_seat") && m_SeatName == 0) {
        m_SeatName = name;
        // wl_seat version 5 added release; stay compatible with older compositors.
        m_SeatVersion = qMin<uint32_t>(version, 5u);
    }
}

void WaylandExtDataControl::onDataOffer(ext_data_control_offer_v1* offer)
{
    // data_offer is followed by one offer event per MIME type, then selection.
    // Collect the types on the offer; onSelection() moves it to m_Offer.
    m_OfferedMimes.clear();
    if (m_PendingOffer != nullptr && m_PendingOffer != offer) {
        ext_data_control_offer_v1_destroy(m_PendingOffer);
    }
    m_PendingOffer = offer;
    ext_data_control_offer_v1_add_listener(offer, &kOfferListener, &m_OfferedMimes);
}

void WaylandExtDataControl::onSelection(ext_data_control_offer_v1* offer)
{
    // setSelection() drains the echo of our own write with a roundtrip, so this
    // normally never fires. Keep it as a fallback for a compositor that
    // delivers the echo late: reading such an offer would block on a pipe
    // nobody serves. Compare as sets so offer order does not matter.
    if (offer != nullptr && !m_OwnOfferedMimes.isEmpty() &&
        m_OfferedMimes.size() == m_OwnOfferedMimes.size()) {
        QStringList a = m_OfferedMimes;
        QStringList b = m_OwnOfferedMimes;
        a.sort(Qt::CaseInsensitive);
        b.sort(Qt::CaseInsensitive);
        if (a == b) {
            if (m_Offer != nullptr && m_Offer != offer) {
                ext_data_control_offer_v1_destroy(m_Offer);
            }
            m_Offer = nullptr;
            m_PendingOffer = nullptr;
            m_OfferedMimes.clear();
            ext_data_control_offer_v1_destroy(offer);
            return;
        }
    }

    if (m_Offer != nullptr && m_Offer != offer) {
        ext_data_control_offer_v1_destroy(m_Offer);
    }
    m_Offer = offer;
    m_PendingOffer = nullptr;
    if (offer == nullptr) {
        m_OfferedMimes.clear();
    }
    emit selectionChanged();
}

void WaylandExtDataControl::onFinished()
{
    // The compositor invalidated the device. Detach so active() reports false
    // until a later registry roundtrip recreates it.
    if (m_Device != nullptr) {
        ext_data_control_device_v1_destroy(m_Device);
        m_Device = nullptr;
    }
}

SourcePayload* WaylandExtDataControl::payloadFor(ext_data_control_source_v1* source)
{
    return m_Payloads.value(source, nullptr);
}

void WaylandExtDataControl::onSourceCancelled(ext_data_control_source_v1* source)
{
    // The compositor will not read from this source again. Free the payload;
    // the proxy itself stays valid until it is destroyed in setSelection() or
    // shutdown().
    delete m_Payloads.take(source);
}

QMimeData* WaylandExtDataControl::cloneSelection()
{
    if (m_Offer == nullptr) {
        return nullptr;
    }

    auto* mime = new QMimeData();
    bool any = false;
    for (const QString& format : m_OfferedMimes) {
        if (!isSyncMime(format)) {
            continue;
        }
        int pipefd[2];
        if (::pipe(pipefd) != 0) {
            continue;
        }
        ext_data_control_offer_v1_receive(m_Offer, format.toUtf8().constData(), pipefd[1]);
        ::close(pipefd[1]);
        wl_display_flush(m_Display);

        // The provider on the other end may be slow or stuck. Never block the
        // GUI thread indefinitely: wait a bounded time per chunk and give up
        // with what was read so far.
        QByteArray bytes;
        char buffer[4096];
        for (;;) {
            struct pollfd pfd{ pipefd[0], POLLIN, 0 };
            if (::poll(&pfd, 1, kReceiveTimeoutMs) <= 0) {
                break;
            }
            const ssize_t n = ::read(pipefd[0], buffer, sizeof(buffer));
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (n == 0) {
                break;
            }
            bytes.append(buffer, static_cast<qsizetype>(n));
        }
        ::close(pipefd[0]);

        if (bytes.isEmpty()) {
            continue;
        }
        mime->setData(format, bytes);
        any = true;
    }
    if (!any) {
        delete mime;
        return nullptr;
    }
    return mime;
}

bool WaylandExtDataControl::hasFileReferences()
{
    if (m_Offer == nullptr) {
        return false;
    }
    for (const QString& format : m_OfferedMimes) {
        if (format.compare(QStringLiteral("text/uri-list"), Qt::CaseInsensitive) == 0) {
            return true;
        }
    }
    return false;
}

bool WaylandExtDataControl::setSelection(const QString& text, const QImage& image,
                                         const QByteArray& pngBytes)
{
    if (m_Device == nullptr || m_Manager == nullptr) {
        return false;
    }

    auto* payload = new SourcePayload();
    payload->text = text.toUtf8();

    if (!image.isNull()) {
        if (!pngBytes.isEmpty()) {
            payload->png = pngBytes;
        } else {
            QBuffer buffer(&payload->png);
            buffer.open(QIODevice::WriteOnly);
            if (!image.save(&buffer, "PNG")) {
                delete payload;
                return false;
            }
        }
    }

    if (payload->text.isEmpty() && payload->png.isEmpty()) {
        delete payload;
        return false;
    }

    ext_data_control_source_v1* source = ext_data_control_manager_v1_create_data_source(m_Manager);
    if (source == nullptr) {
        delete payload;
        return false;
    }

    QStringList offered;
    if (!payload->text.isEmpty()) {
        ext_data_control_source_v1_offer(source, "text/plain;charset=utf-8");
        ext_data_control_source_v1_offer(source, "text/plain");
        ext_data_control_source_v1_offer(source, "UTF8_STRING");
        ext_data_control_source_v1_offer(source, "STRING");
        ext_data_control_source_v1_offer(source, "TEXT");
        offered << QStringLiteral("text/plain;charset=utf-8") << QStringLiteral("text/plain")
                << QStringLiteral("UTF8_STRING") << QStringLiteral("STRING")
                << QStringLiteral("TEXT");
    }
    if (!payload->png.isEmpty()) {
        ext_data_control_source_v1_offer(source, "image/png");
        offered << QStringLiteral("image/png");
    }

    ext_data_control_source_v1_add_listener(source, &kSourceListener, this);
    m_Payloads.insert(source, payload);

    // Install the new selection first, then retire the previous source.
    // Destroying the current source before set_selection makes the compositor
    // emit an intermediate selection(nil), which readers would see as the
    // clipboard being cleared.
    ext_data_control_source_v1* previous = m_OwnSource;
    m_OwnSource = source;

    // Remember what we advertised so the echo can be recognised without a
    // one-shot flag that a second echo or a racing external change could
    // desynchronise.
    m_OwnOfferedMimes = offered;
    ext_data_control_device_v1_set_selection(m_Device, source);
    wl_display_flush(m_Display);

    // Drain the echo the compositor sends for our own write right here, so it
    // never reaches selectionChanged() and never races a real change.
    if (wl_display_roundtrip_queue(m_Display, m_Queue) < 0) {
        // Connection error: the notifier will detach on its next wake.
    }
    m_OwnOfferedMimes.clear();

    if (previous != nullptr) {
        ext_data_control_source_v1_destroy(previous);
        delete m_Payloads.take(previous);
    }

    // Our own write is now the selection. Drop the offer we held so it is not
    // mistaken for an external change.
    if (m_Offer != nullptr) {
        ext_data_control_offer_v1_destroy(m_Offer);
        m_Offer = nullptr;
        m_OfferedMimes.clear();
    }
    if (m_PendingOffer != nullptr) {
        ext_data_control_offer_v1_destroy(m_PendingOffer);
        m_PendingOffer = nullptr;
    }
    return true;
}
