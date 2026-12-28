#include "streaming/wayland/clipboardpipe.h"

#include <QEventLoop>
#include <QTextStream>

#include <csignal>
#include <thread>

namespace {
bool testReceive()
{
    using namespace WaylandClipboard;
    int fds[2];
    if (::pipe(fds) != 0) {
        return false;
    }
    FdGuard reader{ fds[0] }, writer{ fds[1] };
    // Without EOF, a readable prefix must never be returned.
    if (::write(writer.fd, "abc", 3) != 3 ||
        !readToEnd(reader.fd, QDeadlineTimer(50), 10).isEmpty()) {
        return false;
    }
    if (::write(writer.fd, "abcd", 4) != 4 ||
        !readToEnd(reader.fd, QDeadlineTimer(100), 3).isEmpty()) {
        return false;
    }
    if (::write(writer.fd, "end", 3) != 3) {
        return false;
    }
    ::close(writer.fd);
    writer.fd = -1;
    return readToEnd(reader.fd, QDeadlineTimer(100), 3) == "end";
}

enum class Target
{
    Reading,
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
    QByteArray received;
    std::thread consumer;
    if (target == Target::Reading) {
        consumer = std::thread(
            [&]() { received = readToEnd(reader.fd, QDeadlineTimer(4000), payload.size()); });
    } else if (target == Target::Closed) {
        ::close(reader.fd);
        reader.fd = -1;
    }

    QObject owner;
    QEventLoop loop;
    bool responsive = false;
    QTimer::singleShot(0, &loop, [&]() { responsive = true; });
    QTimer::singleShot(4000, &loop, &QEventLoop::quit);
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
        const QByteArray prefix = readToEnd(reader.fd, QDeadlineTimer(100), payload.size());
        return !prefix.isEmpty() && prefix.size() < payload.size();
    }
    return target == Target::Closed || received == payload;
}
} // namespace

bool testClipboardPipe(QTextStream& err)
{
    std::signal(SIGPIPE, SIG_IGN);
    if (!testReceive() || !testSend(Target::Reading) || !testSend(Target::Stalled) ||
        !testSend(Target::Closed)) {
        err << "FAIL: Wayland clipboard pipe transfer\n";
        return false;
    }
    return true;
}
