#pragma once

#include <QByteArray>
#include <QDeadlineTimer>
#include <QSocketNotifier>
#include <QTimer>

#include <cerrno>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <unistd.h>

namespace WaylandClipboard {

constexpr int kTransferTimeoutMs = 2000;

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

// A paste target may stop reading at any time. Keep a reference to the bytes
// even if the source is replaced, and do at most one write per activation.
class PendingWrite : public QSocketNotifier
{
public:
    PendingWrite(int fd, const QByteArray& bytes, QObject* parent)
        : QSocketNotifier(fd, QSocketNotifier::Write, parent), m_Fd{ fd }, m_Bytes(bytes)
    {
        connect(this, &QSocketNotifier::activated, this, &PendingWrite::writeChunk);
        m_IdleTimer.setSingleShot(true);
        m_IdleTimer.setTimerType(Qt::PreciseTimer);
        connect(&m_IdleTimer, &QTimer::timeout, this, &PendingWrite::finish);
        m_IdleTimer.start(kTransferTimeoutMs);
    }

    ~PendingWrite() override { setEnabled(false); }

private:
    void writeChunk()
    {
        const ssize_t n = ::write(m_Fd.fd, m_Bytes.constData() + m_Offset,
                                  static_cast<size_t>(m_Bytes.size() - m_Offset));
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        }
        if (n > 0) {
            m_Offset += n;
        }
        if (n <= 0 || m_Offset == m_Bytes.size()) {
            finish();
        } else {
            // A slow consumer is still making progress. Only time out a stall.
            m_IdleTimer.start();
        }
    }

    void finish()
    {
        m_IdleTimer.stop();
        setEnabled(false);
        deleteLater();
    }

    FdGuard m_Fd;
    QTimer m_IdleTimer;
    QByteArray m_Bytes;
    qsizetype m_Offset = 0;
};

// Takes ownership of the descriptor supplied by the compositor.
inline void send(int fd, const QByteArray& bytes, QObject* parent)
{
    FdGuard guard{ fd };
    if (bytes.isEmpty()) {
        return;
    }
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        return;
    }
    new PendingWrite(fd, bytes, parent);
    guard.fd = -1;
}

// The read end has a single consumer. POLLHUP can still have buffered data.
inline std::optional<QByteArray> readToEnd(int fd, const QDeadlineTimer& deadline, qint64 limit)
{
    QByteArray bytes;
    char buffer[16384];
    struct pollfd pfd{ fd, POLLIN, 0 };
    while (!deadline.hasExpired()) {
        const int ready = ::poll(&pfd, 1, static_cast<int>(deadline.remainingTime()));
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (ready <= 0 || !(pfd.revents & (POLLIN | POLLHUP))) {
            break;
        }
        const ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n == 0) {
            return bytes;
        }
        if (n < 0 || n > limit - bytes.size()) {
            break;
        }
        bytes.append(buffer, n);
    }
    // A prefix without EOF is not valid clipboard content.
    return std::nullopt;
}

} // namespace WaylandClipboard
