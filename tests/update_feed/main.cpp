#include "backend/updatefeed.h"

#include "../update_manifest/testsupport.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QSettings>
#include <QSharedPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#include <functional>

namespace {

using FailureReason = UpdateFeed::FailureReason;
using Result = UpdateFeed::Result;

const int kGraceMs = 1500;
const int kDeadlineMs = 4000;
const qint64 kDefaultTtlMs = 7 * 24 * 3600 * 1000LL;
// updatefeed.cpp 存缓存用的组名
const char kCacheGroup[] = "update-manifest";

bool require(bool condition, const QString& message, QTextStream& err)
{
    if (!condition) {
        err << "FAIL: " << message << '\n';
        err.flush();
    }
    return condition;
}

bool waitUntil(const std::function<bool()>& predicate, int timeoutMs)
{
    QElapsedTimer clock;
    clock.start();
    while (!predicate() && clock.elapsed() < timeoutMs) {
        QEventLoop loop;
        QTimer::singleShot(5, &loop, &QEventLoop::quit);
        loop.exec();
    }
    return predicate();
}

void pause(int ms)
{
    waitUntil([]() { return false; }, ms);
}

// 本地起的一个清单源，行为可配。GET 进来后按 behavior 应答，然后关连接。
class SourceServer : public QTcpServer
{
public:
    struct Behavior
    {
        int status = 200;
        QByteArray body;
        // 原样拼进响应头的额外字段，比如 "Retry-After: 1\r\n"
        QByteArray extraHeaders;
        int delayMs = 0;
        // 不应答，直到客户端放弃
        bool hang = false;
        // 等这个源先收到请求再应答，用来验证两个源是并行的
        SourceServer* respondAfter = nullptr;
        // 只先发 body 的前 headBytes 字节，剩下的过 tailDelayMs 毫秒再发，
        // 用来模拟一个还没下完的大响应
        int headBytes = -1;
        int tailDelayMs = 0;
    };

    explicit SourceServer(QObject* parent = nullptr) : QTcpServer(parent) {}

    bool start() { return listen(QHostAddress::LocalHost); }

    QString url() const
    {
        return QStringLiteral("http://127.0.0.1:%1/manifest.json").arg(serverPort());
    }

    void setBehavior(const Behavior& behavior) { m_Behavior = behavior; }

    void serve(const QByteArray& body, int delayMs = 0)
    {
        setBehavior({ 200, body, QByteArray(), delayMs, false, nullptr });
    }

    void reply(int status, const QByteArray& extraHeaders = QByteArray())
    {
        setBehavior({ status, QByteArray(), extraHeaders, 0, false, nullptr });
    }

    void hang() { setBehavior({ 200, QByteArray(), QByteArray(), 0, true, nullptr }); }

    // 一个没下完的超大响应：先发够触发上限的前一段，剩下的过一会儿才发
    void serveOversized()
    {
        setBehavior({ 200, QByteArray(UpdateManifest::kMaxEnvelopeBytes + 64 * 1024, 'x'),
                      QByteArray(), 0, false, nullptr, UpdateManifest::kMaxEnvelopeBytes + 4096,
                      kDeadlineMs + 2000 });
    }

    int requestCount() const { return m_RequestCount; }

    bool clientDisconnected() const { return m_ClientDisconnected; }

protected:
    void incomingConnection(qintptr socketDescriptor) override
    {
        QTcpSocket* socket = new QTcpSocket(this);
        if (!socket->setSocketDescriptor(socketDescriptor)) {
            delete socket;
            return;
        }

        auto answered = QSharedPointer<bool>::create(false);
        auto respond = [this, socket, answered]() {
            if (*answered) {
                return;
            }
            *answered = true;
            const QByteArray body = m_Behavior.body;
            const QByteArray head =
                m_Behavior.headBytes < 0 ? body : body.left(m_Behavior.headBytes);
            socket->write("HTTP/1.1 " + QByteArray::number(m_Behavior.status) +
                          " Status\r\n"
                          "Content-Type: application/json\r\n" +
                          m_Behavior.extraHeaders +
                          "Content-Length: " + QByteArray::number(body.size()) +
                          "\r\n"
                          "Connection: close\r\n\r\n" +
                          head);
            if (m_Behavior.tailDelayMs <= 0 || head.size() >= body.size()) {
                socket->disconnectFromHost();
                return;
            }
            QTimer::singleShot(m_Behavior.tailDelayMs, socket, [socket, body, head]() {
                socket->write(body.mid(head.size()));
                socket->disconnectFromHost();
            });
        };

        auto seen = QSharedPointer<bool>::create(false);
        auto schedule = [this, respond]() {
            if (m_Behavior.hang) {
                return;
            }
            if (m_Behavior.respondAfter != nullptr) {
                QTimer* poll = new QTimer(this);
                connect(poll, &QTimer::timeout, poll, [this, poll, respond]() {
                    if (m_Behavior.respondAfter->requestCount() > 0) {
                        poll->stop();
                        poll->deleteLater();
                        respond();
                    }
                });
                poll->start(5);
            } else if (m_Behavior.delayMs > 0) {
                QTimer::singleShot(m_Behavior.delayMs, this, respond);
            } else {
                respond();
            }
        };
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, seen, schedule]() {
            socket->readAll();
            if (*seen) {
                return;
            }
            *seen = true;
            ++m_RequestCount;
            schedule();
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
            m_ClientDisconnected = true;
            socket->deleteLater();
        });
    }

private:
    Behavior m_Behavior;
    int m_RequestCount = 0;
    bool m_ClientDisconnected = false;
};

// 一个没人监听的本地端口：连接会被拒
QString refusedUrl()
{
    QTcpServer probe;
    probe.listen(QHostAddress::LocalHost);
    const quint16 port = probe.serverPort();
    probe.close();
    return QStringLiteral("http://127.0.0.1:%1/manifest.json").arg(port);
}

// 签名对不上的清单：内容说 6.5.99，签名却是另一份 payload 的
QByteArray tamperedManifest()
{
    return ManifestTest::envelope(
        ManifestTest::payloadBytes(ManifestTest::payloadForVersion("6.5.99")), ManifestTest::kKeyId,
        ManifestTest::sign(ManifestTest::payloadBytes(ManifestTest::payloadForVersion("6.5.12"))));
}

// 一份 macOS 条目带 os_min 的合法清单
QByteArray manifestRequiring(const QString& version, const char* osMin)
{
    QJsonObject payload = ManifestTest::payloadForVersion(version);
    QJsonObject assets = payload.value("assets").toObject();
    QJsonObject asset = assets.value("macos-universal").toObject();
    asset.insert("os_min", osMin);
    assets.insert("macos-universal", asset);
    payload.insert("assets", assets);
    return ManifestTest::signedPayload(payload);
}

struct Outcome
{
    bool started = false;
    bool succeeded = false;
    Result result;
    FailureReason reason = FailureReason::Offline;
    bool fromCache = false;
    QDateTime fetchedAt;
    int terminalSignals = 0;
};

// 跑一次 fetch，等到它给出结果或者超时。terminalSignals 记下这一回合一共收到几个终结信号：
// 重复的终结信号是 bug，一样要被抓出来。
Outcome runFetch(UpdateFeed& feed, const QVersionNumber& currentVersion,
                 const QString& assetKey = QStringLiteral("macos-universal"),
                 int timeoutMs = kDeadlineMs + 4000, const QString& osVersion = QString())
{
    Outcome outcome;
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);

    auto onSuccess = QObject::connect(
        &feed, &UpdateFeed::succeeded, &loop,
        [&outcome, &loop](const Result& result, bool fromCache, const QDateTime& fetchedAt) {
            if (outcome.terminalSignals == 0) {
                outcome.succeeded = true;
                outcome.result = result;
                outcome.fromCache = fromCache;
                outcome.fetchedAt = fetchedAt;
            }
            ++outcome.terminalSignals;
            loop.quit();
        });
    auto onFailure = QObject::connect(&feed, &UpdateFeed::failed, &loop,
                                      [&outcome, &loop](FailureReason reason) {
                                          if (outcome.terminalSignals == 0) {
                                              outcome.succeeded = false;
                                              outcome.reason = reason;
                                          }
                                          ++outcome.terminalSignals;
                                          loop.quit();
                                      });

    guard.start(timeoutMs);
    outcome.started = feed.fetch(currentVersion, assetKey, osVersion);
    if (outcome.started) {
        // fetch() 可能在返回前就同步给出结果（例如全部源都在限流跳过状态），
        // 那种情况下 quit() 发生在 exec() 之前会被忽略，不再空等超时。
        if (outcome.terminalSignals == 0) {
            loop.exec();
        }
        if (outcome.terminalSignals > 0) {
            // 让事件循环再转 30ms，数一数有没有重复的终结信号
            QTimer::singleShot(30, &loop, &QEventLoop::quit);
            loop.exec();
        }
    }
    QObject::disconnect(onSuccess);
    QObject::disconnect(onFailure);
    return outcome;
}

void clearCache()
{
    QSettings settings;
    settings.beginGroup(kCacheGroup);
    settings.remove("");
    settings.endGroup();
}

QString cachedVersion()
{
    // 缓存存的是签名信封；按测试信任表重新解析出当前 assetKey 的版本
    const QByteArray envelope =
        QSettings().value(QStringLiteral("update-manifest/envelope")).toByteArray();
    if (envelope.isEmpty()) {
        return QString();
    }
    UpdateManifest::Manifest manifest;
    if (UpdateManifest::parse(envelope, ManifestTest::trustTable(),
                              QStringLiteral("macos-universal"),
                              manifest) != UpdateManifest::Status::Valid) {
        return QString();
    }
    return manifest.version;
}

bool cacheHasEnvelope()
{
    return !QSettings().value(QStringLiteral("update-manifest/envelope")).toByteArray().isEmpty();
}

void setCacheAgeDays(int days)
{
    QSettings settings;
    settings.setValue(QStringLiteral("update-manifest/fetchedAt"),
                      QDateTime::currentDateTime().addDays(-days).toMSecsSinceEpoch());
}

bool sourcesAreFetchedInParallelAndHighestVersionWins(QTextStream& err)
{
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer first, second, stuck;
    bool ok = require(first.start() && second.start() && stuck.start(),
                      QStringLiteral("local sources must listen"), err);

    // 第一个源一直等到第二个源收到请求才应答：请求要是串行的，只能等到总时限。
    first.setBehavior({ 200, ManifestTest::manifest("6.5.12"), QByteArray(), 0, false, &second });
    second.serve(ManifestTest::manifest("6.5.13"), 200);
    stuck.hang();
    feed.setTimingAndSourcesForTest({ first.url(), second.url(), stuck.url() }, kDeadlineMs,
                                    kGraceMs, kDefaultTtlMs);

    QElapsedTimer clock;
    clock.start();
    const Outcome outcome = runFetch(feed, QVersionNumber(6, 5, 11));

    ok &= require(outcome.started && outcome.succeeded && outcome.terminalSignals == 1,
                  QStringLiteral("exactly one result arrives for three sources"), err);
    ok &= require(outcome.result.version == QVersionNumber(6, 5, 13) && !outcome.fromCache &&
                      outcome.result.updateAvailable,
                  QStringLiteral("the highest version wins"), err);
    const QString chosenAsset = ManifestTest::assetNameFor("6.5.13");
    ok &= require(outcome.result.asset.sha256 == ManifestTest::contentDigest(chosenAsset) &&
                      outcome.result.asset.url ==
                          "https://github.com/qiin2333/moonlight-qt/releases/download/v6.5.13/" +
                              chosenAsset,
                  QStringLiteral("the chosen manifest's package is passed through"), err);
    ok &= require(first.requestCount() == 1 && second.requestCount() == 1 &&
                      stuck.requestCount() == 1,
                  QStringLiteral("every source is contacted exactly once"), err);
    ok &= require(clock.elapsed() >= kGraceMs - 100 && clock.elapsed() < kGraceMs + 1500,
                  QStringLiteral("the decision waits out the grace period, and no longer"), err);
    ok &= require(waitUntil([&stuck]() { return stuck.clientDisconnected(); }, 2000),
                  QStringLiteral("the source still waiting is cancelled"), err);
    return ok;
}

bool answeredSourcesDecideWithoutTheGracePeriod(QTextStream& err)
{
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer good, missing;
    bool ok =
        require(good.start() && missing.start(), QStringLiteral("local sources must listen"), err);
    good.serve(ManifestTest::manifest("6.5.13"));
    missing.reply(404);
    feed.setTimingAndSourcesForTest({ good.url(), missing.url() }, kDeadlineMs, kGraceMs,
                                    kDefaultTtlMs);

    QElapsedTimer clock;
    clock.start();
    const Outcome outcome = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(outcome.succeeded && outcome.result.version == QVersionNumber(6, 5, 13),
                  QStringLiteral("a 404 from one source does not hide the other"), err);
    ok &= require(clock.elapsed() < kGraceMs - 300,
                  QStringLiteral("no grace wait once every source has answered"), err);
    return ok;
}

bool oneBadSourceDoesNotSpoilTheOthers(QTextStream& err)
{
    struct Kind
    {
        const char* description;
        std::function<void(SourceServer&)> setup;
    };
    const Kind kinds[] = {
        { "404", [](SourceServer& s) { s.reply(404); } },
        { "410", [](SourceServer& s) { s.reply(410); } },
        { "403", [](SourceServer& s) { s.reply(403); } },
        { "429", [](SourceServer& s) { s.reply(429); } },
        { "500", [](SourceServer& s) { s.reply(500); } },
        { "HTML instead of JSON",
          [](SourceServer& s) { s.serve("<html><body>gateway error</body></html>"); } },
        { "a tampered signature", [](SourceServer& s) { s.serve(tamperedManifest()); } },
        { "an oversized body", [](SourceServer& s) { s.serveOversized(); } },
    };

    bool ok = true;
    for (const Kind& kind : kinds) {
        clearCache();
        QNetworkAccessManager nam;
        UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
        SourceServer good, bad;
        ok &=
            require(good.start() && bad.start(), QStringLiteral("local sources must listen"), err);
        good.serve(ManifestTest::manifest("6.5.13"));
        kind.setup(bad);
        feed.setTimingAndSourcesForTest({ good.url(), bad.url() }, kDeadlineMs, kGraceMs,
                                        kDefaultTtlMs);

        const Outcome outcome = runFetch(feed, QVersionNumber(6, 5, 11));
        ok &= require(outcome.succeeded && outcome.terminalSignals == 1 &&
                          outcome.result.version == QVersionNumber(6, 5, 13) && !outcome.fromCache,
                      QStringLiteral("a good source still answers when another returns %1")
                          .arg(kind.description),
                      err);
    }

    // 连接被拒和挂住也一样
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer good, stuck;
    ok &= require(good.start() && stuck.start(), QStringLiteral("local sources must listen"), err);
    good.serve(ManifestTest::manifest("6.5.13"));
    stuck.hang();
    feed.setTimingAndSourcesForTest({ good.url(), refusedUrl(), stuck.url() }, kDeadlineMs,
                                    kGraceMs, kDefaultTtlMs);
    const Outcome outcome = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(outcome.succeeded && outcome.result.version == QVersionNumber(6, 5, 13),
                  QStringLiteral("a good source still answers beside a refused and a hanging one"),
                  err);
    return ok;
}

// 清单只有几 KB。超过 kMaxEnvelopeBytes 的响应不等下完：缓冲一超限就中止，按无效处理。
// 尾部迟迟不来，没拦住的话只能等到总时限，报的是 timeout。
bool anOversizedSourceIsCutOffWhileDownloading(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer source;
    bool ok = require(source.start(), QStringLiteral("local source must listen"), err);
    source.serveOversized();
    feed.setTimingAndSourcesForTest({ source.url() }, kDeadlineMs, kGraceMs, kDefaultTtlMs);

    QElapsedTimer clock;
    clock.start();
    const Outcome outcome = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(!outcome.succeeded && outcome.terminalSignals == 1 &&
                      outcome.reason == FailureReason::Invalid,
                  QStringLiteral("an oversized manifest is discarded as invalid"), err);
    ok &= require(clock.elapsed() < kDeadlineMs,
                  QStringLiteral("the limit is enforced long before the rest arrives"), err);
    ok &= require(waitUntil([&source]() { return source.clientDisconnected(); }, 2000),
                  QStringLiteral("the oversized download is cut off"), err);
    ok &= require(!cacheHasEnvelope(), QStringLiteral("nothing from it reaches the cache"), err);
    return ok;
}

bool rateLimitedSourcesAreSkippedForAWhile(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer good, limited;
    bool ok =
        require(good.start() && limited.start(), QStringLiteral("local sources must listen"), err);
    limited.reply(429, "Retry-After: 1\r\n");
    good.serve(ManifestTest::manifest("6.5.13"));
    feed.setTimingAndSourcesForTest({ good.url(), limited.url() }, kDeadlineMs, kGraceMs,
                                    kDefaultTtlMs);

    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded && limited.requestCount() == 1,
                  QStringLiteral("the limited source is contacted the first time"), err);

    good.serve(ManifestTest::manifest("6.5.14"));
    const Outcome second = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(second.succeeded && second.result.version == QVersionNumber(6, 5, 14) &&
                      limited.requestCount() == 1,
                  QStringLiteral("a source that just refused us is skipped"), err);

    pause(1100);
    good.serve(ManifestTest::manifest("6.5.15"));
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded && limited.requestCount() == 2,
                  QStringLiteral("the source is tried again once Retry-After has passed"), err);

    // 403 且没有 Retry-After：按默认时长跳过。上一步的 429 又开了 1 秒窗口，
    // 等它过去这次请求才真的会打过去。
    pause(1100);
    limited.reply(403);
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded && limited.requestCount() == 3,
                  QStringLiteral("the source answers its next request"), err);
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded && limited.requestCount() == 3,
                  QStringLiteral("a 403 without Retry-After also skips the source"), err);

    // 只剩被限流的源：跳过后按 rejected 报，不再发请求
    clearCache();
    SourceServer onlyLimited;
    ok &= require(onlyLimited.start(), QStringLiteral("local source must listen"), err);
    onlyLimited.reply(403);
    UpdateFeed lonely(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    lonely.setTimingAndSourcesForTest({ onlyLimited.url() }, kDeadlineMs, kGraceMs, kDefaultTtlMs);
    const Outcome refused = runFetch(lonely, QVersionNumber(6, 5, 11));
    ok &= require(!refused.succeeded && refused.terminalSignals == 1 &&
                      refused.reason == FailureReason::Rejected,
                  QStringLiteral("a 403 from every source is rejected"), err);
    const Outcome skipped = runFetch(lonely, QVersionNumber(6, 5, 11));
    ok &= require(!skipped.succeeded && skipped.reason == FailureReason::Rejected &&
                      onlyLimited.requestCount() == 1,
                  QStringLiteral("the skipped source still reports rejected"), err);
    return ok;
}

bool theCacheAnswersWhenEverySourceIsOut(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer source;
    bool ok = require(source.start(), QStringLiteral("local source must listen"), err);
    const QString assetName = ManifestTest::assetNameFor("6.5.20");
    feed.setTimingAndSourcesForTest({ source.url() }, kDeadlineMs, kGraceMs, kDefaultTtlMs);

    source.serve(ManifestTest::manifest("6.5.20"));
    const Outcome fresh = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(fresh.succeeded && !fresh.fromCache &&
                      fresh.result.version == QVersionNumber(6, 5, 20),
                  QStringLiteral("a live answer is not from the cache"), err);
    ok &= require(cachedVersion() == QStringLiteral("6.5.20"),
                  QStringLiteral("the live answer is cached"), err);

    // 在线结果比缓存旧：继续用缓存
    source.serve(ManifestTest::manifest("6.5.12"));
    const Outcome staleSource = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &=
        require(staleSource.succeeded && staleSource.fromCache &&
                    staleSource.result.version == QVersionNumber(6, 5, 20) &&
                    staleSource.fetchedAt.isValid() && cachedVersion() == QStringLiteral("6.5.20"),
                QStringLiteral("an older live answer does not replace the cache"), err);

    // 缓存说有新版本时，再旧也照常提示
    setCacheAgeDays(30);
    source.reply(404);
    const Outcome cachedUpdate = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(cachedUpdate.succeeded && cachedUpdate.fromCache &&
                      cachedUpdate.result.updateAvailable &&
                      cachedUpdate.result.version == QVersionNumber(6, 5, 20) &&
                      cachedUpdate.result.asset.sha256 == ManifestTest::contentDigest(assetName),
                  QStringLiteral("a cached update is offered no matter how old it is"), err);

    // 签名者被移出信任表（撤销/轮换）后，旧缓存不再生效
    {
        const QVector<UpdateManifest::TrustedKey> otherOnly = {
            { QString::fromLatin1(ManifestTest::kOtherKeyId),
              ManifestTest::fixture("other-cert.pem") },
        };
        UpdateFeed untrusted(&nam, otherOnly, QStringLiteral("Moonlight/test"));
        untrusted.setTimingAndSourcesForTest({ source.url() }, kDeadlineMs, kGraceMs,
                                             kDefaultTtlMs);
        const Outcome revoked = runFetch(untrusted, QVersionNumber(6, 5, 11));
        ok &= require(!revoked.succeeded && revoked.reason == FailureReason::NotFound,
                      QStringLiteral("a cache signed by a removed key is ignored"), err);
    }

    // “已是最新”的缓存：有效期内照常回答并带上取回日期，过期按失败处理
    clearCache();
    source.serve(ManifestTest::manifest("6.5.10"));
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded,
                  QStringLiteral("an up-to-date live answer is cached too"), err);
    setCacheAgeDays(3);
    source.reply(404);
    const Outcome cachedFresh = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(cachedFresh.succeeded && cachedFresh.fromCache &&
                      !cachedFresh.result.updateAvailable && cachedFresh.fetchedAt.isValid(),
                  QStringLiteral("a fresh up-to-date cache answers"), err);
    setCacheAgeDays(8);
    const Outcome cachedStale = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(!cachedStale.succeeded && cachedStale.reason == FailureReason::NotFound,
                  QStringLiteral("an expired up-to-date cache is a failure"), err);

    // 同版本覆盖缓存：取回时间刷新
    clearCache();
    source.serve(ManifestTest::manifest("6.5.11"));
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded &&
                      cachedVersion() == QStringLiteral("6.5.11"),
                  QStringLiteral("the current version is cached"), err);
    setCacheAgeDays(20);
    const Outcome same = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(same.succeeded && !same.fromCache, QStringLiteral("an equal live answer wins"),
                  err);
    source.reply(404);
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 11)).succeeded,
                  QStringLiteral("the cache was refreshed by the equal answer"), err);

    // 更新的缓存已过期（说“已是最新”但超过 TTL）：在线结果要写回缓存，
    // 否则这次在线成功之后，紧接着的离线检查仍然只能失败。
    clearCache();
    source.serve(ManifestTest::manifest("6.5.20"));
    ok &= require(runFetch(feed, QVersionNumber(6, 5, 20)).succeeded &&
                      cachedVersion() == QStringLiteral("6.5.20"),
                  QStringLiteral("a newer manifest is cached"), err);
    setCacheAgeDays(8);
    source.serve(ManifestTest::manifest("6.5.19"));
    const Outcome behind = runFetch(feed, QVersionNumber(6, 5, 20));
    ok &= require(
        behind.succeeded && !behind.fromCache && behind.result.version == QVersionNumber(6, 5, 19),
        QStringLiteral("the online answer is used when the newer cache is unusable"), err);
    ok &= require(cachedVersion() == QStringLiteral("6.5.19"),
                  QStringLiteral("the online answer is stored when the newer cache is unusable"),
                  err);
    source.reply(404);
    const Outcome refreshed = runFetch(feed, QVersionNumber(6, 5, 20));
    ok &= require(refreshed.succeeded && refreshed.fromCache,
                  QStringLiteral("the refreshed cache answers the next offline check"), err);

    // 没有缓存且全部出局：报失败，缓存里什么都不留
    clearCache();
    const Outcome nothing = runFetch(feed, QVersionNumber(6, 5, 11));
    ok &= require(!nothing.succeeded && nothing.terminalSignals == 1 &&
                      nothing.reason == FailureReason::NotFound && !cacheHasEnvelope(),
                  QStringLiteral("without a cache the failure is reported and nothing is stored"),
                  err);
    return ok;
}

bool failureReasonsAreClassified(QTextStream& err)
{
    // 三台备用服务器；setup 里决定用哪几台、各自怎么回答
    auto scenarioImpl =
        [&err](const char* description, const std::function<bool(FailureReason)>& accepted,
               const QString& expectation,
               const std::function<void(QVector<SourceServer*>&, QStringList&)>& setup) {
            clearCache();
            QVector<SourceServer*> servers;
            for (int i = 0; i < 3; ++i) {
                servers << new SourceServer();
                servers.last()->start();
            }
            QStringList urls;
            setup(servers, urls);

            QNetworkAccessManager nam;
            UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
            feed.setTimingAndSourcesForTest(urls, 600, kGraceMs, kDefaultTtlMs);
            const Outcome outcome = runFetch(feed, QVersionNumber(6, 5, 11),
                                             QStringLiteral("macos-universal"), 600 + 4000);
            qDeleteAll(servers);
            return require(!outcome.succeeded && outcome.terminalSignals == 1 &&
                               accepted(outcome.reason),
                           QStringLiteral("%1: reason is %2, expected %3")
                               .arg(description)
                               .arg(static_cast<int>(outcome.reason))
                               .arg(expectation),
                           err);
        };
    auto scenario =
        [&scenarioImpl](const char* description, FailureReason expected,
                        const std::function<void(QVector<SourceServer*>&, QStringList&)>& setup) {
            return scenarioImpl(
                description, [expected](FailureReason reason) { return reason == expected; },
                QString::number(static_cast<int>(expected)), setup);
        };

    const auto only404 = [](QVector<SourceServer*>& s, QStringList& u) {
        s[0]->reply(404);
        u << s[0]->url();
    };
    const auto only403 = [](QVector<SourceServer*>& s, QStringList& u) {
        s[0]->reply(403);
        u << s[0]->url();
    };
    const auto only500 = [](QVector<SourceServer*>& s, QStringList& u) {
        s[0]->reply(500);
        u << s[0]->url();
    };
    const auto onlyTampered = [](QVector<SourceServer*>& s, QStringList& u) {
        s[0]->serve(tamperedManifest());
        u << s[0]->url();
    };

    bool ok = true;
    ok &= scenario("every source is 404", FailureReason::NotFound, only404);
    ok &= scenario("404 beside 410", FailureReason::NotFound,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(404);
                       s[1]->reply(410);
                       u << s[0]->url() << s[1]->url();
                   });
    ok &= scenario("404 beside a refused port", FailureReason::NotFound,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(404);
                       u << s[0]->url() << refusedUrl();
                   });
    // 混合的 HTTP 失败（404 + 429）不是网络层失败，调用方还可以去试旧接口
    ok &= scenario("404 beside 429", FailureReason::NotFound,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(404);
                       s[1]->reply(429);
                       u << s[0]->url() << s[1]->url();
                   });
    ok &= scenario("403", FailureReason::Rejected, only403);
    ok &= scenario("403 beside 429", FailureReason::Rejected,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(403);
                       s[1]->reply(429);
                       u << s[0]->url() << s[1]->url();
                   });
    ok &= scenario("403 beside a hanging source", FailureReason::Rejected,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(403);
                       s[1]->hang();
                       u << s[0]->url() << s[1]->url();
                   });
    ok &= scenario("500", FailureReason::Server, only500);
    ok &= scenario("404 beside 500", FailureReason::Server,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(404);
                       s[1]->reply(500);
                       u << s[0]->url() << s[1]->url();
                   });
    ok &= scenario("403 beside 500", FailureReason::Server,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->reply(403);
                       s[1]->reply(500);
                       u << s[0]->url() << s[1]->url();
                   });
    ok &= scenario("a tampered signature", FailureReason::Invalid, onlyTampered);
    ok &= scenario("a tampered signature beside 404", FailureReason::Invalid,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->serve(tamperedManifest());
                       s[1]->reply(404);
                       u << s[0]->url() << s[1]->url();
                   });
    // Windows CI 上，连接关闭端口有时晚于 600ms 截止才报出，因而归为 timeout。
    // 两者都是网络层失败、产品行为一致（不退回旧接口）；其他平台仍严格按 Offline。
    ok &= scenarioImpl(
        "a refused port",
        [](FailureReason reason) {
            return reason == FailureReason::Offline
#if defined(Q_OS_WIN)
                   || reason == FailureReason::Timeout
#endif
                ;
        },
        QStringLiteral("a network-layer reason"),
        [](QVector<SourceServer*>& s, QStringList& u) {
            Q_UNUSED(s)
            u << refusedUrl();
        });
    ok &= scenario("a hanging source", FailureReason::Timeout,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->hang();
                       u << s[0]->url();
                   });
    ok &= scenario("refused beside hanging", FailureReason::Timeout,
                   [](QVector<SourceServer*>& s, QStringList& u) {
                       s[0]->hang();
                       u << refusedUrl() << s[0]->url();
                   });
    return ok;
}

bool theTotalDeadlineCapsEverything(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer first, second;
    bool ok =
        require(first.start() && second.start(), QStringLiteral("local sources must listen"), err);
    first.hang();
    second.hang();
    feed.setTimingAndSourcesForTest({ first.url(), second.url() }, 400, kGraceMs, kDefaultTtlMs);

    QElapsedTimer clock;
    clock.start();
    const Outcome outcome =
        runFetch(feed, QVersionNumber(6, 5, 11), QStringLiteral("macos-universal"), 4000);
    ok &= require(!outcome.succeeded && outcome.terminalSignals == 1 &&
                      outcome.reason == FailureReason::Timeout,
                  QStringLiteral("hanging sources end in a timeout"), err);
    ok &= require(clock.elapsed() >= 380 && clock.elapsed() < 2500,
                  QStringLiteral("the deadline, not the default timeout, ends the round"), err);
    return ok;
}

bool aSecondFetchIsRefusedWhileOneIsRunning(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer stuck;
    bool ok = require(stuck.start(), QStringLiteral("local source must listen"), err);
    stuck.hang();
    feed.setTimingAndSourcesForTest({ stuck.url() }, 400, kGraceMs, kDefaultTtlMs);

    ok &= require(feed.fetch(QVersionNumber(6, 5, 11), QStringLiteral("macos-universal")),
                  QStringLiteral("the first fetch starts"), err);
    ok &= require(!feed.fetch(QVersionNumber(6, 5, 11), QStringLiteral("macos-universal")),
                  QStringLiteral("a second fetch while one is running is refused"), err);

    // 回合在时限处结束后，feed 应能接受下一次检查
    pause(500);
    ok &= require(feed.fetch(QVersionNumber(6, 5, 11), QStringLiteral("macos-universal")),
                  QStringLiteral("the feed accepts fetches again once the round ends"), err);
    pause(500); // 让第二回合也走完再销毁
    return ok;
}

bool everyFailureHasARuleForTheLegacyApi(QTextStream& err)
{
    bool ok = true;
    ok &= require(UpdateFeed::isNetworkLayerFailure(FailureReason::Offline) &&
                      UpdateFeed::isNetworkLayerFailure(FailureReason::Timeout),
                  QStringLiteral("offline and timeout do not fall back to the legacy API"), err);
    ok &= require(!UpdateFeed::isNetworkLayerFailure(FailureReason::Rejected) &&
                      !UpdateFeed::isNetworkLayerFailure(FailureReason::Server) &&
                      !UpdateFeed::isNetworkLayerFailure(FailureReason::Invalid) &&
                      !UpdateFeed::isNetworkLayerFailure(FailureReason::NotFound),
                  QStringLiteral("the other reasons fall back to the legacy API"), err);
    return ok;
}

bool aPlatformWithoutItsOwnPackageStillGetsTheNotesUrl(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer source;
    bool ok = require(source.start(), QStringLiteral("local source must listen"), err);
    feed.setTimingAndSourcesForTest({ source.url() }, kDeadlineMs, kGraceMs, kDefaultTtlMs);

    // os_min 也原样带出来
    source.serve(manifestRequiring("6.5.14", "15.0"));
    const Outcome outcome =
        runFetch(feed, QVersionNumber(6, 5, 11), QStringLiteral("win-aarch64-setup"));
    ok &= require(
        outcome.succeeded && outcome.result.version == QVersionNumber(6, 5, 14) &&
            outcome.result.asset.url.isEmpty() &&
            outcome.result.notesUrl ==
                QStringLiteral("https://github.com/qiin2333/moonlight-qt/releases/tag/v6.5.14"),
        QStringLiteral("a platform without a package falls back to the release page"), err);

    const Outcome withOsMin =
        runFetch(feed, QVersionNumber(6, 5, 11), QStringLiteral("macos-universal"));
    ok &= require(withOsMin.succeeded && withOsMin.result.asset.osMin == QStringLiteral("15.0"),
                  QStringLiteral("os_min is passed through"), err);
    return ok;
}

// 本机不满足 os_min 的版本不算可用的更新：在线时不提示。它进了缓存以后和“已是最新”一样，
// 只在有效期内回答（带取回日期），过期按失败处理，不会拿几个月前的旧缓存说“已是最新”。
bool anIncompatibleReleaseIsTreatedAsUpToDate(QTextStream& err)
{
    clearCache();
    QNetworkAccessManager nam;
    UpdateFeed feed(&nam, ManifestTest::trustTable(), QStringLiteral("Moonlight/test"));
    SourceServer source;
    bool ok = require(source.start(), QStringLiteral("local source must listen"), err);
    feed.setTimingAndSourcesForTest({ source.url() }, kDeadlineMs, kGraceMs, kDefaultTtlMs);
    source.serve(manifestRequiring("6.5.20", "15.0"));

    auto fetchOn = [&feed](const QString& osVersion) {
        return runFetch(feed, QVersionNumber(6, 5, 11), QStringLiteral("macos-universal"),
                        kDeadlineMs + 4000, osVersion);
    };

    // 系统版本够：照常提示
    const Outcome compatible = fetchOn(QStringLiteral("15.3"));
    ok &= require(compatible.succeeded && !compatible.fromCache &&
                      compatible.result.updateAvailable &&
                      compatible.result.version == QVersionNumber(6, 5, 20),
                  QStringLiteral("a release the machine can run is offered"), err);

    // 系统版本不够：同一个版本不提示
    const Outcome incompatible = fetchOn(QStringLiteral("14.5"));
    ok &= require(incompatible.succeeded && !incompatible.fromCache &&
                      !incompatible.result.updateAvailable &&
                      incompatible.result.version == QVersionNumber(6, 5, 20) &&
                      incompatible.result.asset.osMin == QStringLiteral("15.0"),
                  QStringLiteral("a release whose os_min is not met is not offered"), err);

    // 全部源出局之后：有效期内的缓存照常回答并带上取回日期，过期的按失败处理
    source.reply(404);
    setCacheAgeDays(3);
    const Outcome cachedFresh = fetchOn(QStringLiteral("14.5"));
    ok &= require(cachedFresh.succeeded && cachedFresh.fromCache &&
                      !cachedFresh.result.updateAvailable && cachedFresh.fetchedAt.isValid(),
                  QStringLiteral("a fresh cache of an incompatible release answers as up to date"),
                  err);
    setCacheAgeDays(30);
    const Outcome cachedStale = fetchOn(QStringLiteral("14.5"));
    ok &= require(!cachedStale.succeeded && cachedStale.reason == FailureReason::NotFound,
                  QStringLiteral("an expired cache of an incompatible release is a failure"), err);

    // 同一份过期缓存，对满足 os_min 的机器仍是可装的更新，再旧也照常提示
    const Outcome stillOffered = fetchOn(QStringLiteral("15.3"));
    ok &= require(
        stillOffered.succeeded && stillOffered.fromCache && stillOffered.result.updateAvailable,
        QStringLiteral("the same cache still offers the update to a compatible machine"), err);
    return ok;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);

    // 缓存隔离：不用真实用户设置
    QTemporaryDir settingsDir;
    QCoreApplication::setOrganizationName(QStringLiteral("MoonlightTests"));
    QCoreApplication::setApplicationName(QStringLiteral("UpdateFeed"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDir.path());

    QTextStream err(stderr);
    bool ok = true;

    ok &= sourcesAreFetchedInParallelAndHighestVersionWins(err);
    ok &= answeredSourcesDecideWithoutTheGracePeriod(err);
    ok &= oneBadSourceDoesNotSpoilTheOthers(err);
    ok &= anOversizedSourceIsCutOffWhileDownloading(err);
    ok &= rateLimitedSourcesAreSkippedForAWhile(err);
    ok &= theCacheAnswersWhenEverySourceIsOut(err);
    ok &= failureReasonsAreClassified(err);
    ok &= theTotalDeadlineCapsEverything(err);
    ok &= aSecondFetchIsRefusedWhileOneIsRunning(err);
    ok &= everyFailureHasARuleForTheLegacyApi(err);
    ok &= aPlatformWithoutItsOwnPackageStillGetsTheNotesUrl(err);
    ok &= anIncompatibleReleaseIsTreatedAsUpToDate(err);

    if (ok) {
        QTextStream(stdout) << "update_feed=passed\n";
    }
    return ok ? 0 : 1;
}
