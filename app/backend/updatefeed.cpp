#include "updatefeed.h"

#include "versionutils.h"

#include <QDateTime>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QTimeZone>

#include <utility>

namespace {

// 清单源。并行请求，不排顺序：快慢由网络自己决定，版本高低由 decide() 决定。
// 阶段 3 决定 CDN 之后，把那条地址加在这里即可，客户端不用再改。
const char* kManifestSourceUrls[] = {
    "https://github.com/qiin2333/moonlight-qt/releases/latest/download/moonlight-vplus-update.json",
};

// 403/429 的响应没有 Retry-After 时，这个源默认先放多久
const int kDefaultRetryAfterSeconds = 10 * 60;
const int kMaxRetryAfterSeconds = 60 * 60;

const char kCacheGroup[] = "update-manifest";

// Retry-After 有两种形态：秒数，或 HTTP 日期（RFC 9110）。两种都认；
// 都不认时返回 -1，由调用方按默认时长处理。
int parseRetryAfterSeconds(const QByteArray& header)
{
    const QString text = QString::fromLatin1(header).trimmed();
    if (text.isEmpty()) {
        return -1;
    }

    bool ok = false;
    const int seconds = text.toInt(&ok);
    if (ok) {
        return seconds;
    }

    QDateTime when = QDateTime::fromString(text, Qt::RFC2822Date);
    if (!when.isValid()) {
        // IMF-fixdate（"Wed, 21 Oct 2015 07:28:00 GMT"）：不依赖 locale 手动解
        static const QRegularExpression imfFixdate(
            QStringLiteral("^(?:[A-Za-z]{3},\\s*)?(\\d{1,2})\\s+([A-Za-z]{3})\\s+(\\d{4})\\s+"
                           "(\\d{2}):(\\d{2}):(\\d{2})\\s+GMT$"));
        const QRegularExpressionMatch match = imfFixdate.match(text);
        if (match.hasMatch()) {
            static const char* const kMonths[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
            const QString monthText = match.captured(2);
            int month = 0;
            for (int i = 0; i < 12; ++i) {
                if (monthText.compare(QLatin1String(kMonths[i]), Qt::CaseInsensitive) == 0) {
                    month = i + 1;
                    break;
                }
            }
            if (month > 0) {
                const QDate date(match.captured(3).toInt(), month, match.captured(1).toInt());
                const QTime time(match.captured(4).toInt(), match.captured(5).toInt(),
                                 match.captured(6).toInt());
                if (date.isValid() && time.isValid()) {
                    when = QDateTime(date, time, QTimeZone::utc());
                }
            }
        }
    }
    if (!when.isValid()) {
        return -1;
    }
    return int(QDateTime::currentDateTimeUtc().secsTo(when.toUTC()));
}

QNetworkRequest manifestRequest(const QUrl& url, const QString& userAgent)
{
    QNetworkRequest request(url);

    // GitHub 的固定地址要求 User-Agent
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent);
    request.setRawHeader("Accept", "application/json");

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);
#else
    request.setAttribute(QNetworkRequest::HTTP2AllowedAttribute, true);
#endif
    return request;
}

} // namespace

UpdateFeed::UpdateFeed(QNetworkAccessManager* nam,
                       const QVector<UpdateManifest::TrustedKey>& trustedKeys,
                       const QString& userAgent, QObject* parent)
    : QObject(parent), m_Nam(nam), m_TrustedKeys(trustedKeys), m_UserAgent(userAgent)
{
    for (const char* url : kManifestSourceUrls) {
        m_SourceUrls << QString::fromLatin1(url);
    }
}

bool UpdateFeed::isNetworkLayerFailure(UpdateFeed::FailureReason reason)
{
    return reason == FailureReason::Offline || reason == FailureReason::Timeout;
}

void UpdateFeed::setTimingAndSourcesForTest(const QStringList& sourceUrls, int totalDeadlineMs,
                                            int graceMs, int upToDateCacheTtlMs)
{
    m_SourceUrls = sourceUrls;
    m_TotalDeadlineMs = totalDeadlineMs;
    m_GraceMs = graceMs;
    m_UpToDateCacheTtlMs = upToDateCacheTtlMs;
    m_RetryNotBefore.clear();
}

bool UpdateFeed::fetch(const QVersionNumber& currentVersion, const QString& assetKey)
{
    if (m_DeadlineTimer != nullptr) {
        // 上一回合还没结束
        return false;
    }

    m_CurrentVersion = currentVersion;
    m_AssetKey = assetKey;
    m_Decided = false;
    m_GraceElapsed = false;

    m_Sources.clear();
    m_Sources.resize(m_SourceUrls.size());

    for (int i = 0; i < m_SourceUrls.size(); ++i) {
        if (QDateTime::currentDateTime() < m_RetryNotBefore.value(m_SourceUrls.at(i))) {
            // 这个源上次把我们拒了，本回合直接跳过
            m_Sources[i].kind = SourceState::SkippedRateLimited;
            m_Sources[i].decided = true;
            continue;
        }

        QNetworkReply* reply = m_Nam->get(manifestRequest(QUrl(m_SourceUrls.at(i)), m_UserAgent));
        m_Sources[i].reply = reply;
        // Steam Link 的 Qt 5.14 没有 setTransferTimeout()，用手工定时器兜住挂住的连接。
        // 定时器挂在 reply 下面，不会比请求活得更久。
        QTimer* timeout = new QTimer(reply);
        timeout->setSingleShot(true);
        connect(reply, &QNetworkReply::finished, timeout, &QTimer::stop);
        connect(timeout, &QTimer::timeout, this,
                [this, i, reply]() { handleSourceTimedOut(i, reply); });
        timeout->start(m_TotalDeadlineMs);
        m_Sources[i].timeoutTimer = timeout;
        connect(reply, &QNetworkReply::finished, this, &UpdateFeed::handleSourceFinished);
    }

    m_DeadlineTimer = new QTimer(this);
    m_DeadlineTimer->setSingleShot(true);
    connect(m_DeadlineTimer, &QTimer::timeout, this, [this]() {
        qWarning() << "Update manifest fetch hit the total deadline";
        for (int i = 0; i < m_Sources.size(); ++i) {
            if (m_Sources.at(i).kind == SourceState::Pending) {
                m_Sources[i].kind = SourceState::TimedOut;
                m_Sources[i].decided = true;
                abortSource(i);
            }
        }
        decide(true);
    });
    m_DeadlineTimer->start(m_TotalDeadlineMs);

    tryToDecide();
    return true;
}

void UpdateFeed::handleSourceTimedOut(int index, QNetworkReply* reply)
{
    if (index >= m_Sources.size() || m_Sources.at(index).reply != reply || !reply->isRunning()) {
        return;
    }

    qWarning() << "Update manifest source timed out:" << m_SourceUrls.at(index);
    m_Sources[index].kind = SourceState::TimedOut;
    m_Sources[index].decided = true;
    abortSource(index);
    tryToDecide();
}

void UpdateFeed::handleSourceFinished()
{
    QNetworkReply* reply = static_cast<QNetworkReply*>(sender());
    int index = -1;
    for (int i = 0; i < m_Sources.size(); ++i) {
        if (m_Sources.at(i).reply == reply) {
            index = i;
            break;
        }
    }
    reply->deleteLater();
    if (index < 0) {
        // 不是这一回合在跟踪的回复（abort() 之后同步到的那次 finished）
        return;
    }
    SourceState& source = m_Sources[index];
    // 回复马上要被回收：指针先摘掉，回合收尾时不再去碰它。
    // 超时定时器挂在回复下面，跟着一起销毁。
    source.reply = nullptr;
    source.timeoutTimer = nullptr;

    if (source.decided) {
        // 已经被宽限期或总时限取消过
        return;
    }
    source.decided = true;

    if (source.kind == SourceState::TimedOut) {
        // 定时器先到，把它标的超时保留下来
        tryToDecide();
        return;
    }

    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (reply->error() == QNetworkReply::NoError && httpStatus / 100 == 2) {
        const QByteArray body = reply->readAll();
        UpdateManifest::Manifest manifest;
        const UpdateManifest::Status status =
            UpdateManifest::parse(body, m_TrustedKeys, m_AssetKey, manifest);
        if (status == UpdateManifest::Status::Valid) {
            source.kind = SourceState::Valid;
            source.manifest = manifest;
            source.envelope = body;
            startGraceTimer();
        } else {
            qWarning() << "Update manifest from" << m_SourceUrls.at(index)
                       << "was rejected:" << static_cast<int>(status);
            source.kind = SourceState::Invalid;
        }
    } else if (reply->error() == QNetworkReply::NoError) {
        // 2xx 之外的成功传输：也是坏的
        qWarning() << "Update manifest source returned HTTP" << httpStatus << ":"
                   << m_SourceUrls.at(index);
        source.kind =
            httpStatus == 404 || httpStatus == 410 ? SourceState::Missing : SourceState::Server;
    } else if (httpStatus == 403 || httpStatus == 429) {
        int seconds = parseRetryAfterSeconds(reply->rawHeader("Retry-After"));
        if (seconds < 0) {
            seconds = kDefaultRetryAfterSeconds;
        }
        seconds = qBound(1, seconds, kMaxRetryAfterSeconds);
        m_RetryNotBefore.insert(m_SourceUrls.at(index),
                                QDateTime::currentDateTime().addSecs(seconds));
        qWarning() << "Update manifest source refused the request (" << httpStatus << ") for"
                   << seconds << "seconds:" << m_SourceUrls.at(index);
        source.kind = SourceState::Rejected;
    } else if (httpStatus / 100 == 5) {
        qWarning() << "Update manifest source returned HTTP" << httpStatus << ":"
                   << m_SourceUrls.at(index);
        source.kind = SourceState::Server;
    } else if (httpStatus != 0) {
        // 其余 4xx 与 404 同等对待：这个地址上没有清单
        qWarning() << "Update manifest source returned HTTP" << httpStatus << ":"
                   << m_SourceUrls.at(index);
        source.kind = SourceState::Missing;
    } else {
        // 没有 HTTP 状态码：连接层没打通（DNS 失败、被拒、握手失败……）
        qDebug() << "Update manifest source unreachable:" << m_SourceUrls.at(index)
                 << reply->error() << reply->errorString();
        source.kind = SourceState::Network;
    }

    tryToDecide();
}

void UpdateFeed::startGraceTimer()
{
    if (m_GraceTimer != nullptr) {
        return;
    }
    // 第一份有效清单到了。宽限期内其他源的有效清单也参与选高版本，
    // 到点后取消还没回来的请求，用现有的结果做决定。
    m_GraceTimer = new QTimer(this);
    m_GraceTimer->setSingleShot(true);
    connect(m_GraceTimer, &QTimer::timeout, this, [this]() {
        m_GraceElapsed = true;
        for (int i = 0; i < m_Sources.size(); ++i) {
            if (m_Sources.at(i).kind == SourceState::Pending) {
                m_Sources[i].kind = SourceState::Cancelled;
                m_Sources[i].decided = true;
                abortSource(i);
            }
        }
        tryToDecide();
    });
    m_GraceTimer->start(m_GraceMs);
}

void UpdateFeed::abortSource(int index)
{
    SourceState& source = m_Sources[index];
    // 先摘掉再 abort()：abort() 会同步触发 finished，重入的 handleSourceFinished
    // 找不到这个回复，就不会把刚标好的取消/超时改写成别的结果。
    QNetworkReply* reply = source.reply;
    source.reply = nullptr;
    source.timeoutTimer = nullptr;
    if (reply != nullptr && reply->isRunning()) {
        reply->abort();
    }
}

void UpdateFeed::tryToDecide()
{
    if (m_Decided) {
        return;
    }

    bool anyValid = false;
    bool allDecided = true;
    for (const SourceState& source : std::as_const(m_Sources)) {
        anyValid |= source.kind == SourceState::Valid;
        allDecided &= source.kind != SourceState::Pending;
    }

    // 有有效清单时再等满宽限期收齐其他源；全都定局了就不等了
    if (allDecided || (anyValid && m_GraceElapsed)) {
        decide(false);
    }
}

UpdateFeed::FailureReason UpdateFeed::classifyFailure(bool deadlineHit) const
{
    int responses = 0;
    int missing = 0;
    int rejected = 0;
    bool anyInvalid = false;
    bool anyServer = false;
    bool anyTimedOut = false;

    for (const SourceState& source : m_Sources) {
        switch (source.kind) {
        case SourceState::Valid:
            // 不会走到：decide() 里有效清单另走一条路
            break;
        case SourceState::Invalid:
            anyInvalid = true;
            ++responses;
            break;
        case SourceState::Missing:
            ++missing;
            ++responses;
            break;
        case SourceState::Rejected:
            ++rejected;
            ++responses;
            break;
        case SourceState::SkippedRateLimited:
            // 上一回合刚被拒，这一回合连问都没问：视同被拒
            ++rejected;
            ++responses;
            break;
        case SourceState::Server:
            anyServer = true;
            ++responses;
            break;
        case SourceState::Network:
            // 连接层就没打通，不算响应
            break;
        case SourceState::TimedOut:
            anyTimedOut = true;
            break;
        case SourceState::Pending:
        case SourceState::Cancelled:
            break;
        }
    }

    // 设计稿 2.1 的顺序：invalid > 全 404/410 > 全 403/429 > 有 5xx > 没有响应
    if (anyInvalid) {
        return FailureReason::Invalid;
    }
    if (responses > 0 && responses == missing) {
        return FailureReason::NotFound;
    }
    if (responses > 0 && responses == rejected) {
        return FailureReason::Rejected;
    }
    if (anyServer) {
        return FailureReason::Server;
    }
    // 混合的 HTTP 失败（例如一个源 404、另一个 429）归不了上面的整类，
    // 但响应说明网络是通的，仍按非网络层处理，让调用方可以去试旧接口。
    if (responses > 0 && missing > 0) {
        return FailureReason::NotFound;
    }
    if (responses > 0 && rejected > 0) {
        return FailureReason::Rejected;
    }
    if (anyTimedOut || deadlineHit) {
        return FailureReason::Timeout;
    }
    return FailureReason::Offline;
}

UpdateManifest::Manifest UpdateFeed::loadCache(bool& valid) const
{
    valid = false;
    const QSettings settings;
    const QByteArray envelope = settings.value(QString(kCacheGroup) + "/envelope").toByteArray();
    const QDateTime fetchedAt = QDateTime::fromMSecsSinceEpoch(
        settings.value(QString(kCacheGroup) + "/fetchedAt").toLongLong());
    if (envelope.isEmpty() || !fetchedAt.isValid()) {
        return UpdateManifest::Manifest();
    }

    // 缓存的是信封原文：按当前的信任表和 assetKey 重新验签解析。
    // 证书从信任表里移除（撤销/轮换）之后，用旧证书签的缓存也随之失效；
    // 条目也按当前 assetKey 重新选，不会拿别的平台的包顶上。
    UpdateManifest::Manifest manifest;
    if (UpdateManifest::parse(envelope, m_TrustedKeys, m_AssetKey, manifest) !=
        UpdateManifest::Status::Valid) {
        qWarning() << "Cached update manifest is no longer trusted; discarding";
        return UpdateManifest::Manifest();
    }

    valid = true;
    return manifest;
}

void UpdateFeed::storeCache(const QByteArray& envelope) const
{
    if (envelope.isEmpty()) {
        return;
    }
    QSettings settings;
    settings.beginGroup(kCacheGroup);
    settings.setValue("envelope", envelope);
    settings.setValue("fetchedAt", QDateTime::currentMSecsSinceEpoch());
    settings.endGroup();
}

UpdateFeed::Result UpdateFeed::cacheToResult(const UpdateManifest::Manifest& manifest,
                                             bool& usable) const
{
    usable = false;
    const QVersionNumber version = VersionUtils::parseRelease(manifest.version);
    if (version.isNull()) {
        return Result();
    }

    Result result;
    result.version = version;
    result.publishedAt = manifest.publishedAt;
    result.notesUrl = manifest.notesUrl;
    result.asset = manifest.asset;
    result.updateAvailable = VersionUtils::compare(result.version, m_CurrentVersion) > 0;

    if (result.updateAvailable) {
        // 缓存说有新版本：照常提示。地址带版本号、摘要在缓存里，缓存再旧也不会变。
        usable = true;
        return result;
    }

    // 缓存说已是最新：只在有效期内回答，过期按失败处理
    QSettings settings;
    const QDateTime fetchedAt = QDateTime::fromMSecsSinceEpoch(
        settings.value(QString(kCacheGroup) + "/fetchedAt").toLongLong());
    if (fetchedAt.isValid() &&
        fetchedAt.msecsTo(QDateTime::currentDateTime()) <= m_UpToDateCacheTtlMs) {
        usable = true;
    } else {
        qDebug() << "Cached update manifest is expired";
    }
    return result;
}

void UpdateFeed::decide(bool deadlineHit)
{
    if (m_Decided) {
        return;
    }
    m_Decided = true;
    if (m_DeadlineTimer != nullptr) {
        m_DeadlineTimer->stop();
        m_DeadlineTimer->deleteLater();
        m_DeadlineTimer = nullptr;
    }
    if (m_GraceTimer != nullptr) {
        m_GraceTimer->stop();
        m_GraceTimer->deleteLater();
        m_GraceTimer = nullptr;
    }
    for (int i = 0; i < m_Sources.size(); ++i) {
        abortSource(i);
    }

    // 1) 在线结果：取版本最高的有效清单
    UpdateManifest::Manifest best;
    QByteArray bestEnvelope;
    bool haveBest = false;
    for (const SourceState& source : std::as_const(m_Sources)) {
        if (source.kind != SourceState::Valid) {
            continue;
        }
        if (!haveBest || VersionUtils::compare(VersionUtils::parseRelease(source.manifest.version),
                                               VersionUtils::parseRelease(best.version)) > 0) {
            best = source.manifest;
            bestEnvelope = source.envelope;
            haveBest = true;
        }
    }

    if (haveBest) {
        // 在线结果比缓存旧时保留缓存（2.2）。缓存过期不能回答时，手里的在线结果
        // 仍然有效。
        bool cacheValid = false;
        const UpdateManifest::Manifest cached = loadCache(cacheValid);
        if (cacheValid && VersionUtils::compare(VersionUtils::parseRelease(cached.version),
                                                VersionUtils::parseRelease(best.version)) > 0) {
            qDebug() << "Update manifest sources are behind the cache:" << best.version << "<"
                     << cached.version;
            bool usable = false;
            const Result result = cacheToResult(cached, usable);
            if (usable) {
                emit succeeded(
                    result, true,
                    QDateTime::fromMSecsSinceEpoch(
                        QSettings().value(QString(kCacheGroup) + "/fetchedAt").toLongLong()));
                return;
            }
            // 更新的缓存已过期、答不了这次检查：用在线结果回答，并把它写回缓存，
            // 否则这次在线成功之后，紧接着的离线检查仍然只能失败。
        }
        storeCache(bestEnvelope);

        Result result;
        result.version = VersionUtils::parseRelease(best.version);
        result.publishedAt = best.publishedAt;
        result.notesUrl = best.notesUrl;
        result.asset = best.asset;
        result.updateAvailable = VersionUtils::compare(result.version, m_CurrentVersion) > 0;
        emit succeeded(result, false, QDateTime());
        return;
    }

    // 2) 全部源出局：缓存（2.2）
    bool cacheValid = false;
    const UpdateManifest::Manifest cached = loadCache(cacheValid);
    if (cacheValid) {
        bool usable = false;
        const Result result = cacheToResult(cached, usable);
        if (usable) {
            emit succeeded(
                result, true,
                QDateTime::fromMSecsSinceEpoch(
                    QSettings().value(QString(kCacheGroup) + "/fetchedAt").toLongLong()));
            return;
        }
    }

    // 3) 失败分类（2.1）
    emit failed(classifyFailure(deadlineHit));
}
