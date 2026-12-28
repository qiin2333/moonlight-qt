#include "waylandextdatacontrol.h"
#include "clipboardpipe.h"
#include "../clipboardsync.h"

#include "wayland-ext-data-control-client-protocol.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QSocketNotifier>
#include <QGuiApplication>
#include <QImage>
#include <QIODevice>
#include <QMimeData>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <QtGui/qguiapplication_platform.h>

#include <wayland-client.h>
#include <wayland-client-protocol.h>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <memory>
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
    static void onPrimarySelection(WaylandExtDataControl* self, ext_data_control_offer_v1* offer)
    {
        self->onPrimarySelection(offer);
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

using WaylandClipboard::FdGuard;
using WaylandClipboard::kTransferTimeoutMs;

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
    WaylandClipboard::send(fd, bytes, self);
    guard.fd = -1;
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
    Q_UNUSED(device)
    WaylandExtDataControlAccess::onPrimarySelection(static_cast<WaylandExtDataControl*>(data),
                                                    offer);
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

    auto* self = new WaylandExtDataControl(parent);
    if (!self->initialize()) {
        delete self;
        return nullptr;
    }
    return self;
}

bool WaylandExtDataControl::initialize()
{
    m_Display = wl_display_connect(nullptr);
    if (m_Display == nullptr) {
        return false;
    }

    m_Registry = wl_display_get_registry(m_Display);
    if (m_Registry == nullptr) {
        return false;
    }
    wl_registry_add_listener(m_Registry, &kRegistryListener, this);

    if (wl_display_roundtrip(m_Display) < 0) {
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

    m_Device = ext_data_control_manager_v1_get_data_device(m_Manager, m_Seat);
    if (m_Device == nullptr) {
        return false;
    }
    ext_data_control_device_v1_add_listener(m_Device, &kDeviceListener, this);

    // The protocol sends the current selection right after binding.
    if (wl_display_roundtrip(m_Display) < 0 || !active()) {
        return false;
    }

    // A paste target closing its pipe early must not terminate the helper.
    std::signal(SIGPIPE, SIG_IGN);
    const int fd = wl_display_get_fd(m_Display);
    m_Notifier = new QSocketNotifier(fd, QSocketNotifier::Read, this);
    QObject::connect(m_Notifier, &QSocketNotifier::activated, this,
                     &WaylandExtDataControl::onDisplayReadable);
    m_WriteNotifier = new QSocketNotifier(fd, QSocketNotifier::Write, this);
    connect(m_WriteNotifier, &QSocketNotifier::activated, this, [this]() {
        if (!flushDisplay()) {
            failConnection();
        }
    });
    return flushDisplay();
}

bool WaylandExtDataControl::flushDisplay()
{
    const bool blocked = wl_display_flush(m_Display) < 0;
    if (blocked && errno != EAGAIN) {
        return false;
    }
    m_WriteNotifier->setEnabled(blocked);
    return true;
}

bool WaylandExtDataControl::refreshSelection()
{
    if (!active()) {
        return false;
    }

    // Dispatch queued events and read the socket, including selections split
    // across several reads. Do not pump Qt events inside the file guard.
    QDeadlineTimer deadline(kTransferTimeoutMs);
    struct pollfd socket{ wl_display_get_fd(m_Display), POLLIN, 0 };
    do {
        onDisplayReadable();
        if (!active()) {
            return false;
        }
        const int ready = ::poll(&socket, 1, 0);
        if (ready == 0) {
            // A partial offer has not yet been classified as regular or primary.
            return m_PendingOffer == nullptr;
        }
        if (ready < 0 && errno != EINTR) {
            failConnection();
            return false;
        }
    } while (!deadline.hasExpired());
    return false;
}

void WaylandExtDataControl::onDisplayReadable()
{
    // A synchronous roundtrip may already have consumed the readiness event.
    // read_events uses a nonblocking socket, and we are the only reader.
    if (wl_display_prepare_read(m_Display) == 0 && wl_display_read_events(m_Display) < 0) {
        failConnection();
    } else if (wl_display_dispatch_pending(m_Display) < 0 || !active() || !flushDisplay()) {
        failConnection();
    }
}

void WaylandExtDataControl::failConnection()
{
    shutdown();
    emit connectionLost();
}

void WaylandExtDataControl::shutdown()
{
    if (m_Notifier != nullptr) {
        m_Notifier->setEnabled(false);
        m_Notifier->deleteLater();
        m_Notifier = nullptr;
        m_WriteNotifier->setEnabled(false);
        m_WriteNotifier->deleteLater();
        m_WriteNotifier = nullptr;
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
    if (m_Display != nullptr) {
        wl_display_disconnect(m_Display);
        m_Display = nullptr;
    }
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
    // The protocol sends data_offer and its MIME events immediately before
    // either selection or primary_selection. Preserve the current selection
    // until we know which one this offer belongs to.
    m_PendingOffer = offer;
    m_PendingMimes.clear();
    ext_data_control_offer_v1_add_listener(offer, &kOfferListener, &m_PendingMimes);
}

void WaylandExtDataControl::onPrimarySelection(ext_data_control_offer_v1* offer)
{
    if (offer != nullptr) {
        Q_ASSERT(offer == m_PendingOffer);
        m_PendingOffer = nullptr;
        m_PendingMimes.clear();
        ext_data_control_offer_v1_destroy(offer);
    }
}

void WaylandExtDataControl::onSelection(ext_data_control_offer_v1* offer)
{
    if (m_Offer != nullptr) {
        ext_data_control_offer_v1_destroy(m_Offer);
    }
    m_Offer = offer;
    m_OfferedMimes.clear();
    if (offer != nullptr) {
        Q_ASSERT(offer == m_PendingOffer);
        m_PendingOffer = nullptr;
        m_OfferedMimes.swap(m_PendingMimes);
        // Receiving our own data would wait for a send event on this same
        // thread. An unrelated copy can have exactly the same text formats.
        if (!m_EchoMime.isEmpty() && m_OfferedMimes.contains(QString::fromLatin1(m_EchoMime))) {
            ext_data_control_offer_v1_destroy(m_Offer);
            m_Offer = nullptr;
            m_OfferedMimes.clear();
            return;
        }
    }
    emit selectionChanged();
}

void WaylandExtDataControl::onFinished()
{
    // The caller tears down the connection once dispatch has returned.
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

std::optional<QByteArray>
WaylandExtDataControl::receive(const QString& format, const QDeadlineTimer& deadline, qint64 limit)
{
    int pipefd[2];
    if (::pipe2(pipefd, O_CLOEXEC) != 0) {
        return {};
    }
    FdGuard reader{ pipefd[0] };
    ext_data_control_offer_v1_receive(m_Offer, format.toUtf8().constData(), pipefd[1]);
    ::close(pipefd[1]);
    if (!flushDisplay()) {
        failConnection();
        return {};
    }
    if (m_WriteNotifier->isEnabled()) {
        return {};
    }

    return WaylandClipboard::readToEnd(reader.fd, deadline, limit);
}

qint64 WaylandExtDataControl::readUriList(QMimeData& mime, const QDeadlineTimer& deadline)
{
    const QString uriList = QStringLiteral("text/uri-list");
    for (const QString& format : m_OfferedMimes) {
        if (format.compare(uriList, Qt::CaseInsensitive) == 0) {
            const auto bytes = receive(format, deadline, ClipboardSync::MAX_BLOB_BYTES);
            if (!bytes) {
                return -1;
            }
            if (!bytes->isEmpty()) {
                mime.setData(uriList, *bytes);
            }
            return bytes->size();
        }
    }
    return 0;
}

QMimeData* WaylandExtDataControl::cloneSelection()
{
    if (m_Offer == nullptr) {
        return nullptr;
    }

    // All formats share one time and memory budget. Read URI lists first so
    // a slow image cannot hide file references from the outbound guard.
    QDeadlineTimer deadline(kTransferTimeoutMs);
    auto mime = std::make_unique<QMimeData>();
    const qint64 uriBytes = readUriList(*mime, deadline);
    if (uriBytes < 0) {
        return nullptr;
    }
    qint64 remaining = ClipboardSync::MAX_BLOB_BYTES - uriBytes;
    for (const QString& format : m_OfferedMimes) {
        if (remaining == 0 || deadline.hasExpired()) {
            break;
        }
        if (!WaylandClipboard::isImageMime(format) &&
            !format.startsWith(QStringLiteral("text/plain"), Qt::CaseInsensitive) &&
            !format.startsWith(QStringLiteral("text/html"), Qt::CaseInsensitive)) {
            continue;
        }
        const auto bytes = receive(format, deadline, remaining);
        if (!active()) {
            return nullptr;
        }
        if (bytes && !bytes->isEmpty()) {
            mime->setData(format, *bytes);
            remaining -= bytes->size();
        }
    }
    return WaylandClipboard::canPublishSnapshot(m_OfferedMimes, mime->formats()) ? mime.release()
                                                                                 : nullptr;
}

bool WaylandExtDataControl::hasFileReferences()
{
    if (m_Offer == nullptr) {
        return false;
    }
    // Preserve the local clipboard if the offered URI list cannot be read.
    QMimeData mime;
    return readUriList(mime, QDeadlineTimer(kTransferTimeoutMs)) < 0 ||
           ClipboardSync::hasFileReferences(&mime);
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

    if ((payload->text.isEmpty() && payload->png.isEmpty()) ||
        payload->text.size() > ClipboardSync::MAX_BLOB_BYTES ||
        payload->png.size() > ClipboardSync::MAX_BLOB_BYTES) {
        delete payload;
        return false;
    }

    ext_data_control_source_v1* source = ext_data_control_manager_v1_create_data_source(m_Manager);
    if (source == nullptr) {
        delete payload;
        return false;
    }

    if (!payload->text.isEmpty()) {
        ext_data_control_source_v1_offer(source, "text/plain;charset=utf-8");
        ext_data_control_source_v1_offer(source, "text/plain");
        ext_data_control_source_v1_offer(source, "UTF8_STRING");
        ext_data_control_source_v1_offer(source, "STRING");
        ext_data_control_source_v1_offer(source, "TEXT");
    }
    if (!payload->png.isEmpty()) {
        ext_data_control_source_v1_offer(source, "image/png");
    }
    m_EchoMime = "application/x-moonlight-clipboard-" +
                 QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
    ext_data_control_source_v1_offer(source, m_EchoMime.constData());

    ext_data_control_source_v1_add_listener(source, &kSourceListener, this);
    m_Payloads.insert(source, payload);

    // Install the new selection first, then retire the previous source.
    // Destroying the current source before set_selection makes the compositor
    // emit an intermediate selection(nil), which readers would see as the
    // clipboard being cleared.
    ext_data_control_source_v1* previous = m_OwnSource;
    m_OwnSource = source;

    // Retire the old offer before dispatch. A new external selection may
    // arrive during the roundtrip and must survive the write.
    if (m_Offer != nullptr) {
        ext_data_control_offer_v1_destroy(m_Offer);
        m_Offer = nullptr;
        m_OfferedMimes.clear();
    }
    ext_data_control_device_v1_set_selection(m_Device, source);
    const bool success = wl_display_roundtrip(m_Display) >= 0 && active();

    if (previous != nullptr) {
        ext_data_control_source_v1_destroy(previous);
        delete m_Payloads.take(previous);
    }

    if (!success || !flushDisplay()) {
        failConnection();
        return false;
    }
    return true;
}
