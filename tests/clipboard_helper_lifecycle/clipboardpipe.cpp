#include "streaming/wayland/clipboardpipe.h"
#include "streaming/wayland/waylandextdatacontrol.h"

#include <QEventLoop>
#include <QTextStream>
#include <QThread>

#include <csignal>
#include <thread>

namespace {
bool testSnapshotFormats()
{
    using WaylandClipboard::canPublishSnapshot;
    const QString text = QStringLiteral("text/plain");
    const QString png = QStringLiteral("image/png");
    const QString jpeg = QStringLiteral("image/jpeg");
    return canPublishSnapshot({ text, png, jpeg }, { text, png }) &&
           canPublishSnapshot({ text, jpeg, png }, { text, png }) &&
           canPublishSnapshot({ png, jpeg }, { jpeg }) &&
           !canPublishSnapshot({ text, png, jpeg }, { text }) &&
           !canPublishSnapshot({ text, QStringLiteral("application/x-qt-image") }, { text }) &&
           canPublishSnapshot({ text }, { text }) && !canPublishSnapshot({ png }, {});
}

bool testReceive()
{
    using namespace WaylandClipboard;
    int fds[2];
    if (::pipe(fds) != 0) {
        return false;
    }
    FdGuard reader{ fds[0] }, writer{ fds[1] };
    // Without EOF, a readable prefix must never be returned.
    if (::write(writer.fd, "abc", 3) != 3 || readToEnd(reader.fd, QDeadlineTimer(50), 10)) {
        return false;
    }
    if (::write(writer.fd, "abcd", 4) != 4 || readToEnd(reader.fd, QDeadlineTimer(100), 3)) {
        return false;
    }
    if (::write(writer.fd, "end", 3) != 3) {
        return false;
    }
    ::close(writer.fd);
    writer.fd = -1;
    const auto complete = readToEnd(reader.fd, QDeadlineTimer(100), 3);
    // EOF without bytes is a valid empty URI list, unlike a timeout.
    const auto empty = readToEnd(reader.fd, QDeadlineTimer(100), 3);
    return complete && *complete == "end" && empty && empty->isEmpty();
}

enum class Target
{
    Reading,
    Slow,
    Stalled,
    Closed
};

bool testSend(Target target)
{
    using namespace WaylandClipboard;
    int fds[2];
    if (::pipe(fds) != 0) {
        return false;
    }
    FdGuard reader{ fds[0] };
    const QByteArray payload(1024 * 1024, 'x');
    std::optional<QByteArray> received;
    std::thread consumer;
    if (target == Target::Reading) {
        consumer = std::thread(
            [&]() { received = readToEnd(reader.fd, QDeadlineTimer(4000), payload.size()); });
    } else if (target == Target::Slow) {
        // Bound the pipe capacity so the writer must keep serving data for
        // longer than the idle timeout, even on systems with large pipes.
        if (::fcntl(reader.fd, F_SETPIPE_SZ, 4096) < 0) {
            ::close(fds[1]);
            return false;
        }
        consumer = std::thread([&]() {
            QByteArray bytes;
            char buffer[4096];
            struct pollfd pfd{ reader.fd, POLLIN, 0 };
            while (::poll(&pfd, 1, 3000) > 0) {
                const ssize_t n = ::read(reader.fd, buffer, sizeof(buffer));
                if (n <= 0) {
                    if (n == 0) {
                        received = bytes;
                    }
                    return;
                }
                bytes.append(buffer, n);
                QThread::msleep(11);
            }
        });
    } else if (target == Target::Closed) {
        ::close(reader.fd);
        reader.fd = -1;
    }

    QObject owner;
    QEventLoop loop;
    bool responsive = false;
    QTimer::singleShot(0, &loop, [&]() { responsive = true; });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    WaylandClipboard::send(fds[1], payload, &owner);
    if (!owner.children().isEmpty()) {
        QObject::connect(owner.children().first(), &QObject::destroyed, &loop, &QEventLoop::quit);
        loop.exec();
    }
    if (consumer.joinable()) {
        consumer.join();
    }
    if (!responsive || !owner.children().isEmpty()) {
        return false;
    }
    if (target == Target::Stalled) {
        // The timeout must close the writer even when no bytes were consumed.
        const auto prefix = readToEnd(reader.fd, QDeadlineTimer(100), payload.size());
        return prefix && !prefix->isEmpty() && prefix->size() < payload.size();
    }
    return target == Target::Closed || received == payload;
}
} // namespace

bool testClipboardPipe(QTextStream& err)
{
    if (!testSnapshotFormats()) {
        err << "FAIL: Wayland clipboard snapshot formats\n";
        return false;
    }
    std::signal(SIGPIPE, SIG_IGN);
    if (!testReceive() || !testSend(Target::Reading) || !testSend(Target::Slow) ||
        !testSend(Target::Stalled) || !testSend(Target::Closed)) {
        err << "FAIL: Wayland clipboard pipe transfer\n";
        return false;
    }
    return true;
}
