#include "../../app/backend/reconnectbudget.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QTcpServer>
#include <QTcpSocket>
#include <thread>
#include <chrono>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost))
        return 1;
    unsigned accepted = 0;
    QObject::connect(&server, &QTcpServer::newConnection, [&] {
        auto* socket = server.nextPendingConnection();
        ++accepted;
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
            if (socket->peek(8).startsWith("GET /ok ")) {
                socket->readAll();
                socket->write(
                    "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
                socket->disconnectFromHost();
            }
        });
    });
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy::NoProxy);
    const QString base = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
    auto run = [&](ReconnectBudget& budget, QString path) {
        auto* reply = manager.get(QNetworkRequest(QUrl(base + path)));
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        budget.waitForRequest(loop);
        if (!reply->isFinished())
            reply->abort();
        const bool ok = reply->error() == QNetworkReply::NoError && reply->readAll() == "ok";
        delete reply;
        return ok;
    };
    QElapsedTimer elapsed;
    elapsed.start();
    ReconnectBudget cancelled(30000);
    std::thread cancel([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        cancelled.cancel();
    });
    const bool unexpectedSuccess = run(cancelled, "/stall");
    cancel.join();
    if (unexpectedSuccess || !cancelled.stopped() || elapsed.elapsed() > 1500 || !accepted)
        return 2;
    qInfo("cancelled stalled HTTP in %lld ms", static_cast<long long>(elapsed.restart()));
    ReconnectBudget expires(180);
    if (run(expires, "/stall") || !expires.stopped() || elapsed.elapsed() > 1500)
        return 3;
    qInfo("deadline stopped stalled HTTP in %lld ms", static_cast<long long>(elapsed.elapsed()));
    ReconnectBudget independent(3000);
    if (!run(independent, "/ok") || independent.stopped())
        return 4;
    qInfo("independent HTTP request completed");
    return 0;
}
