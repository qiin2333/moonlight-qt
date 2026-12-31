#include "autoupdatechecker.h"
#include "buildversion.h"
#include "path.h"
#include "portableupdateinstaller.h"
#include "updatemanifest.h"
#include "updateprompt.h"
#include "versionutils.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>
#include <QLocale>
#include <QRegularExpression>

// GitHub repository for update checks
#define GITHUB_OWNER "qiin2333"
#define GITHUB_REPO "moonlight-qt"

namespace {

QString failureReasonCode(UpdateFeed::FailureReason reason)
{
    switch (reason) {
    case UpdateFeed::FailureReason::Offline:
        return QStringLiteral("offline");
    case UpdateFeed::FailureReason::Timeout:
        return QStringLiteral("timeout");
    case UpdateFeed::FailureReason::Rejected:
        return QStringLiteral("rejected");
    case UpdateFeed::FailureReason::Server:
        return QStringLiteral("server");
    case UpdateFeed::FailureReason::Invalid:
        return QStringLiteral("invalid");
    case UpdateFeed::FailureReason::NotFound:
        // 不是失败：调用方已经退回旧 API，这里到不了
        return QStringLiteral("server");
    }
    return QStringLiteral("server");
}

// 旧接口失败时的原因归类，口径和清单源一致
QString legacyFailureReason(QNetworkReply* reply)
{
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (httpStatus == 403 || httpStatus == 429) {
        return QStringLiteral("rejected");
    }
    // 总时限到点 abort() 的回复可能已经带着响应头的状态码：
    // 取消要先于状态码归类为超时，否则界面会显示成服务器错误。
    if (reply->error() == QNetworkReply::OperationCanceledError) {
        return QStringLiteral("timeout");
    }
    if (httpStatus != 0) {
        return QStringLiteral("server");
    }
    switch (reply->error()) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::RemoteHostClosedError:
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::UnknownNetworkError:
        return QStringLiteral("offline");
    default:
        // 超时和中断都归到这里：本机现在的网络发不出这个请求
        return QStringLiteral("timeout");
    }
}

} // namespace

AutoUpdateChecker::AutoUpdateChecker(QObject* parent) : QObject(parent)
{
    m_Nam = new QNetworkAccessManager(this);
    m_PortableUpdateInstaller = new PortableUpdateInstaller(this);
    connect(m_PortableUpdateInstaller, &PortableUpdateInstaller::downloadProgress, this,
            &AutoUpdateChecker::downloadProgress);
    connect(m_PortableUpdateInstaller, &PortableUpdateInstaller::verifying, this,
            &AutoUpdateChecker::verifying);
    connect(m_PortableUpdateInstaller, &PortableUpdateInstaller::verified, this,
            &AutoUpdateChecker::verified);

    // Never communicate over HTTP
    m_Nam->setStrictTransportSecurityEnabled(true);

    // Allow HTTP redirects
    m_Nam->setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);

    connect(m_Nam, &QNetworkAccessManager::finished, this,
            &AutoUpdateChecker::handleUpdateCheckRequestFinished);

    m_UpdateFeed = new UpdateFeed(m_Nam, UpdateManifest::trustedKeys(),
                                  QString("Moonlight/%1").arg(VERSION_STR), this);
    connect(m_UpdateFeed, &UpdateFeed::succeeded, this,
            &AutoUpdateChecker::handleManifestSucceeded);
    connect(m_UpdateFeed, &UpdateFeed::failed, this, &AutoUpdateChecker::handleManifestFailed);

    QString currentVersion(VERSION_STR);
    qDebug() << "Current Moonlight version:" << currentVersion;
    m_CurrentVersion = VersionUtils::parseRelease(currentVersion);

    // Should at least have a 1.0-style version number
    Q_ASSERT(m_CurrentVersion.segmentCount() > 1);

    connect(m_PortableUpdateInstaller, &PortableUpdateInstaller::onPortableUpdateStatusChanged,
            this, &AutoUpdateChecker::onPortableUpdateStatusChanged);
    connect(m_PortableUpdateInstaller, &PortableUpdateInstaller::onPortableUpdateFailed, this,
            &AutoUpdateChecker::onPortableUpdateFailed);
}

bool AutoUpdateChecker::supportsUpdateCheck() const
{
#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || defined(STEAM_LINK) || defined(APP_IMAGE)
    return true;
#else
    return false;
#endif
}

QString AutoUpdateChecker::releasePageUrl() const
{
    return QStringLiteral("https://github.com/%1/%2/releases/latest")
        .arg(GITHUB_OWNER, GITHUB_REPO);
}

bool AutoUpdateChecker::canInstallUpdate(const QString& url) const
{
    // 发布页兜底（没有摘要）不该进安装器：交给浏览器
    static const QRegularExpression digest(QStringLiteral("^(?:sha256:)?[a-fA-F0-9]{64}\\z"));
    return m_PortableUpdateInstaller->supportsInAppUpdate() && url == m_UpdateDownloadUrl &&
           digest.match(m_UpdateAssetDigest).hasMatch();
}

void AutoUpdateChecker::installUpdate(QString url)
{
    const QString expectedDigest = url == m_UpdateDownloadUrl ? m_UpdateAssetDigest : QString();
    m_PortableUpdateInstaller->installUpdate(url, expectedDigest);
}

void AutoUpdateChecker::start()
{
    beginCheck(false);
}

bool AutoUpdateChecker::checkForUpdates()
{
    return beginCheck(true);
}

bool AutoUpdateChecker::cancelDownload()
{
    return m_PortableUpdateInstaller->cancelDownload();
}

bool AutoUpdateChecker::skipUpdate(const QString& version)
{
    if (version.isEmpty() || version != m_OfferedVersion)
        return false;
    QSettings settings;
    return UpdatePrompt::skip(settings, version);
}

void AutoUpdateChecker::requestReleaseNotes(const QString& version)
{
    // The signed feed contains a release page, not its body. Fetch only
    // display text for this exact tag. Never use these assets for installation.
    static const QRegularExpression numeric(QStringLiteral("^[0-9]+(?:\\.[0-9]+){2}\\z"));
    if ((version != m_OfferedVersion && version != m_CurrentVersion.toString()) ||
        !numeric.match(version).hasMatch()) {
        emit releaseNotesReady(version, {});
        return;
    }
    const auto tag = m_ReleaseTag == version ? version : QStringLiteral("v") + version;
    const auto saved = QSettings().value("updates/notes").toMap();
    if (saved.value("tag").toString() == tag) {
        const auto cached = saved.value("body").toString();
        if (!cached.isEmpty()) {
            emit releaseNotesReady(version, cached.left(8192));
            return;
        }
    }
    if (m_NotesReply) {
        auto* previous = m_NotesReply;
        m_NotesReply = nullptr;
        previous->abort();
    }
    QNetworkRequest request(
        QUrl(QStringLiteral("https://api.github.com/repos/%1/%2/releases/tags/%3")
                 .arg(GITHUB_OWNER, GITHUB_REPO, tag)));
    request.setHeader(QNetworkRequest::UserAgentHeader, QString("Moonlight/%1").arg(VERSION_STR));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    auto* reply = m_NotesReply = m_Nam->get(request);
    constexpr int limit = 256 * 1024;
    reply->setReadBufferSize(limit + 1);
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > limit)
            reply->abort();
    });
    QTimer::singleShot(6000, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, version, tag] {
        reply->deleteLater();
        if (m_NotesReply != reply)
            return;
        m_NotesReply = nullptr;
        QString notes;
        if (reply->error() == QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
            reply->bytesAvailable() <= limit) {
            const auto release = QJsonDocument::fromJson(reply->readAll()).object();
            if (release.value("tag_name").toString() == tag && !release.value("draft").toBool() &&
                !release.value("prerelease").toBool())
                notes = release.value("body").toString().trimmed().left(8192);
        }
        if (!notes.isEmpty()) {
            QSettings().setValue("updates/notes", QVariantMap{ { "tag", tag }, { "body", notes } });
        }
        emit releaseNotesReady(version, notes);
    });
}

void AutoUpdateChecker::offerUpdate(const QString& version, const QString& url,
                                    const QString& digest, const QString& page, const QString& name,
                                    qint64 size, const QString& notes)
{
    m_OfferedVersion = VersionUtils::parseRelease(version).toString();
    m_ReleaseTag = version;
    const QUrl target(url);
    const QUrl release(page);
    const auto https = [](const QUrl& u) {
        return u.isValid() && u.scheme() == "https" && !u.host().isEmpty() &&
               u.userInfo().isEmpty();
    };
    const QString notesUrl = https(release) ? page : releasePageUrl();
    m_UpdateDownloadUrl = https(target) ? url : notesUrl;
    m_UpdateAssetDigest = https(target) ? digest : QString();
    emit onUpdateAvailable(version, m_UpdateDownloadUrl);
    if (!UpdatePrompt::shouldShow(QSettings(), m_OfferedVersion, m_ManualCheck))
        return;

    emit updateOffered({ { "manual", m_ManualCheck },
                         { "version", m_OfferedVersion },
                         { "current", m_CurrentVersion.toString() },
                         { "url", m_UpdateDownloadUrl },
                         { "page", notesUrl },
                         { "name", name.left(256) },
                         { "size", size > 0 ? QLocale().formattedDataSize(size) : QString() },
                         { "notes", notes.trimmed().left(8192) },
                         { "installable", canInstallUpdate(m_UpdateDownloadUrl) } });
}

bool AutoUpdateChecker::beginCheck(bool manual)
{
    if (!supportsUpdateCheck()) {
        return false;
    }

    if (m_UpdateCheckInProgress) {
        m_ManualCheck |= manual;
        // The automatic startup check may still be running. Do not let a
        // newly opened settings page wait for a signal it cannot observe.
        return false;
    }

    m_ManualCheck = manual;
    m_UpdateCheckInProgress = true;
    m_UpdateCheckClock.start();
    emit onUpdateCheckStarted();

#if defined(Q_OS_WIN32) || defined(Q_OS_DARWIN) || defined(STEAM_LINK) || defined(APP_IMAGE)
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0) && QT_VERSION < QT_VERSION_CHECK(5, 15, 1) &&         \
    !defined(QT_NO_BEARERMANAGEMENT)
    // HACK: Set network accessibility to work around QTBUG-80947 (introduced in Qt 5.14.0 and fixed
    // in Qt 5.15.1)
    QT_WARNING_PUSH
    QT_WARNING_DISABLE_DEPRECATED
    m_Nam->setNetworkAccessible(QNetworkAccessManager::Accessible);
    QT_WARNING_POP
#endif

    // 并行取所有清单源；全部失败才按原因考虑退回旧接口
    const QString assetKey =
        UpdateManifest::assetKeyFor(UpdateManifest::platformForThisBuild(),
                                    QSysInfo::buildCpuArchitecture(), isPortableInstall());
    m_UpdateFeed->fetch(m_CurrentVersion, assetKey, QSysInfo::productVersion());
#endif

    return true;
}

void AutoUpdateChecker::handleManifestSucceeded(const UpdateFeed::Result& result, bool fromCache,
                                                const QDateTime& fetchedAt)
{
    // 没有可装的更新：版本不比当前高，或者本机不满足它的 os_min。缓存只能保证
    // “截至某日”如此，所以来自缓存的回答都带上取回日期。
    if (!result.updateAvailable) {
        if (fromCache) {
            emit onUpdateCheckUsedCache(fetchedAt.date().toString(QStringLiteral("yyyy-MM-dd")));
        } else if (m_ManualCheck && VersionUtils::compare(result.version, m_CurrentVersion) == 0) {
            m_ReleaseTag = UpdatePrompt::releaseTag(result.version.toString(), result.notesUrl);
            emit updateOffered({ { "manual", true },
                                 { "latest", true },
                                 { "current", m_CurrentVersion.toString() },
                                 { "page", result.notesUrl } });
        }
        finishCheck(false);
        return;
    }

    const QString url = !result.asset.url.isEmpty() ? result.asset.url : result.notesUrl;
    offerUpdate(UpdatePrompt::releaseTag(result.version.toString(), result.notesUrl), url,
                result.asset.sha256, result.notesUrl, result.asset.name, result.asset.size, {});
    finishCheck(true);
}

void AutoUpdateChecker::handleManifestFailed(UpdateFeed::FailureReason reason)
{
    if (UpdateFeed::isNetworkLayerFailure(reason)) {
        // 断网或超时时旧接口同样不通，不再等一轮
        failCheck(failureReasonCode(reason));
        return;
    }

    // invalid / rejected / server / 还没有清单：退回旧接口
    if (QDateTime::currentDateTime() < m_LegacyApiBlockedUntil) {
        qDebug() << "GitHub API is rate limited until" << m_LegacyApiBlockedUntil;
        failCheck(QStringLiteral("rejected"));
        return;
    }
    startLegacyApiCheck();
}

void AutoUpdateChecker::startLegacyApiCheck()
{
    // 整个检查（清单 + 旧接口）共用一个总时限：清单源可能已经用掉大半，
    // 旧接口只拿剩下的时间，不能再来一个完整的 15 秒。
    static const qint64 kTotalCheckBudgetMs = 15000;
    const qint64 remainingMs = kTotalCheckBudgetMs - m_UpdateCheckClock.elapsed();
    if (remainingMs <= 0) {
        failCheck(QStringLiteral("timeout"));
        return;
    }

    // Query GitHub Releases API for the latest release
    QUrl url(QString("https://api.github.com/repos/%1/%2/releases/latest")
                 .arg(GITHUB_OWNER, GITHUB_REPO));
    QNetworkRequest request(url);

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    // Keep a manual check from leaving its button busy forever when the
    // network is unavailable but the connection never closes.
    request.setTransferTimeout(int(remainingMs));
#endif

    // GitHub API requires a User-Agent header
    request.setHeader(QNetworkRequest::UserAgentHeader, QString("Moonlight/%1").arg(VERSION_STR));
    // Request JSON response
    request.setRawHeader("Accept", "application/vnd.github+json");

#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, true);
#else
    request.setAttribute(QNetworkRequest::HTTP2AllowedAttribute, true);
#endif
    QNetworkReply* reply = m_Nam->get(request);
    m_LegacyReply = reply;
    // Some macOS network paths can remain in DNS/connect state without
    // honoring QNetworkRequest::setTransferTimeout(). Abort explicitly so
    // the UI always receives a terminal result. Parent the timer to the
    // reply so it cannot outlive the request or touch a deleted reply.
    QTimer* timeout = new QTimer(reply);
    timeout->setSingleShot(true);
    connect(reply, &QNetworkReply::finished, timeout, &QTimer::stop);
    connect(timeout, &QTimer::timeout, this, [this, reply]() {
        if (!reply->isRunning()) {
            return;
        }

        qWarning() << "Update check timed out";
        reply->abort();
        // abort() 会同步触发 handleUpdateCheckRequestFinished()，它先把回合
        // 结束掉；这里只在它没来得及处理时兜底，失败原因只发一次。
        if (m_UpdateCheckInProgress) {
            failCheck(QStringLiteral("timeout"));
        }
    });
    timeout->start(int(remainingMs));
}

void AutoUpdateChecker::finishCheck(bool updateAvailable)
{
    m_UpdateCheckInProgress = false;
    emit onUpdateCheckFinished(updateAvailable);
}

void AutoUpdateChecker::failCheck(const QString& reason)
{
    m_UpdateCheckInProgress = false;
    emit onUpdateCheckFailed(reason);
}

QString AutoUpdateChecker::getPreferredAssetSuffix() const
{
#if defined(Q_OS_DARWIN)
    // Older releases can have architecture-specific DMGs. Universal DMGs
    // and legacy unqualified names match the .dmg fallback below.
    return QStringLiteral("-") + QSysInfo::buildCpuArchitecture() + QStringLiteral(".dmg");
#elif defined(APP_IMAGE)
    QString architecture = QSysInfo::buildCpuArchitecture().toLower();
    if (architecture == QStringLiteral("arm64")) {
        architecture = QStringLiteral("aarch64");
    }
    return QStringLiteral("-") + architecture + QStringLiteral(".AppImage");
#else
    return QString();
#endif
}

QString AutoUpdateChecker::getExpectedAssetSuffix() const
{
#if defined(Q_OS_WIN32)
    return isPortableInstall() ? QStringLiteral(".zip") : QStringLiteral(".exe");
#elif defined(Q_OS_DARWIN)
    return QStringLiteral(".dmg");
#elif defined(APP_IMAGE)
    return QStringLiteral(".AppImage");
#else
    return QString();
#endif
}

bool AutoUpdateChecker::isPortableInstall() const
{
#if defined(Q_OS_WIN32)
    return QFile::exists(QDir(Path::getPortableRootDir()).filePath("portable.dat"));
#else
    return false;
#endif
}

QString AutoUpdateChecker::getExpectedAssetPrefix() const
{
#if defined(Q_OS_WIN32)
    if (isPortableInstall()) {
        return QStringLiteral("Moonlight-VPlus-Portable-%1-").arg(getCurrentBuildArch());
    }

    return QStringLiteral("Moonlight-VPlus-Setup-");
#else
    return QString();
#endif
}

QString AutoUpdateChecker::getCurrentBuildArch() const
{
    QString buildArch = QSysInfo::buildCpuArchitecture();

    if (buildArch == "x86_64") {
        return QStringLiteral("x64");
    } else if (buildArch == "i386") {
        return QStringLiteral("x86");
    }

    return buildArch.toLower();
}

void AutoUpdateChecker::handleUpdateCheckRequestFinished(QNetworkReply* reply)
{
    if (reply != m_LegacyReply) {
        // 清单源也走 m_Nam，它们的回复由 UpdateFeed 自己处理
        return;
    }
    m_LegacyReply = nullptr;

    Q_ASSERT(reply->isFinished());

    // 清单源出局后旧接口是最后一道兜底；它自己失败时也要给出原因
    auto fail = [this, reply]() {
        // 限流看的是 HTTP 状态码：Qt 对 403/429 报的是 ContentAccessDenied，
        // 不能放在 NoError 分支里，否则限流窗口永远记不下来。传输层错误
        // 没有状态码（0），自然被跳过。
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (httpStatus == 403 || httpStatus == 429) {
            // 记下限流窗口，窗口结束前不再去撞
            const QByteArray reset = reply->rawHeader("x-ratelimit-reset");
            bool valid = false;
            const qint64 resetSeconds = reset.toLongLong(&valid);
            if (valid && resetSeconds > 0) {
                m_LegacyApiBlockedUntil = QDateTime::fromSecsSinceEpoch(resetSeconds + 1);
            } else {
                m_LegacyApiBlockedUntil = QDateTime::currentDateTime().addSecs(10 * 60);
            }
        }
        failCheck(legacyFailureReason(reply));
    };

    if (reply->error() == QNetworkReply::NoError) {
        QTextStream stream(reply);

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        stream.setEncoding(QStringConverter::Utf8);
#else
        stream.setCodec("UTF-8");
#endif

        // Read all data and queue the reply for deletion
        QString jsonString = stream.readAll();
        reply->deleteLater();

        QJsonParseError error;
        QJsonDocument jsonDoc = QJsonDocument::fromJson(jsonString.toUtf8(), &error);
        if (jsonDoc.isNull()) {
            qWarning() << "GitHub release response malformed:" << error.errorString();
            fail();
            return;
        }

        if (!jsonDoc.isObject()) {
            qWarning() << "GitHub release response is not a JSON object";
            fail();
            return;
        }

        QJsonObject releaseObj = jsonDoc.object();

        // GitHub Releases API response format:
        // {
        //   "tag_name": "v6.3.0",
        //   "name": "Release 6.3.0",
        //   "html_url": "https://github.com/owner/repo/releases/tag/v6.3.0",
        //   "prerelease": false,
        //   "draft": false,
        //   "assets": [
        //     {
        //       "name": "MoonlightSetup-x64-6.3.0.exe",
        //       "browser_download_url": "https://github.com/..."
        //     }
        //   ]
        // }

        // Skip pre-releases and drafts
        if (releaseObj["prerelease"].toBool(false) || releaseObj["draft"].toBool(false)) {
            qDebug() << "Latest GitHub release is a pre-release or draft, skipping";
            finishCheck(false);
            return;
        }

        if (!releaseObj.contains("tag_name") || !releaseObj["tag_name"].isString()) {
            qWarning() << "GitHub release missing tag_name";
            fail();
            return;
        }

        QString tagName = releaseObj["tag_name"].toString();
        qDebug() << "Latest GitHub release tag:" << tagName;

        // Parse version from tag (strip 'v' prefix if present)
        const QVersionNumber latestVersion = VersionUtils::parseRelease(tagName);
        if (m_CurrentVersion.segmentCount() < 2 || latestVersion.segmentCount() < 2) {
            qWarning() << "Invalid release version:" << QStringLiteral(VERSION_STR) << tagName;
            fail();
            return;
        }

        int res = VersionUtils::compare(m_CurrentVersion, latestVersion);
        if (res < 0) {
            // Current version is older than latest release
            qDebug() << "Update available:" << tagName;

            // Try to find a platform-specific download URL from assets
            QString downloadUrl;
            QString assetDigest;
            QJsonObject selectedAsset;
            QString expectedPrefix = getExpectedAssetPrefix();
            QString expectedSuffix = getExpectedAssetSuffix();

            QString preferredSuffix = getPreferredAssetSuffix();

            if (!expectedSuffix.isEmpty() && releaseObj.contains("assets") &&
                releaseObj["assets"].isArray()) {
                QJsonArray assets = releaseObj["assets"].toArray();

                // 后备候选：后缀对得上但不带本机架构后缀的那个（旧 release 的命名）
                QString fallbackUrl;
                QString fallbackName;
                QString fallbackDigest;
                QJsonObject fallbackAsset;

                for (const auto& asset : std::as_const(assets)) {
                    if (asset.isObject()) {
                        QJsonObject assetObj = asset.toObject();
                        QString assetName = assetObj["name"].toString();
                        bool prefixMatches =
                            expectedPrefix.isEmpty() ||
                            assetName.startsWith(expectedPrefix, Qt::CaseInsensitive);
#if defined(Q_OS_WIN32)
                        // Accept pre-rebrand assets while users transition from Moonlight PC.
                        if (!prefixMatches) {
                            const QString legacyPrefix =
                                isPortableInstall() ? QStringLiteral("MoonlightPortable-%1-")
                                                          .arg(getCurrentBuildArch())
                                                    : QStringLiteral("MoonlightSetup-");
                            prefixMatches = assetName.startsWith(legacyPrefix, Qt::CaseInsensitive);
                        }
#endif
                        bool suffixMatches =
                            assetName.endsWith(expectedSuffix, Qt::CaseInsensitive);

                        if (!prefixMatches || !suffixMatches) {
                            continue;
                        }

                        if (!preferredSuffix.isEmpty() &&
                            assetName.endsWith(preferredSuffix, Qt::CaseInsensitive)) {
                            downloadUrl = assetObj["browser_download_url"].toString();
                            assetDigest = assetObj["digest"].toString();
                            selectedAsset = assetObj;
                            qDebug() << "Found matching asset for this architecture:" << assetName;
                            break;
                        }

                        // Universal and legacy unqualified assets are valid fallbacks.
                        // Leave another architecture's package for its own clients.
                        bool isOtherArchAsset =
                            assetName.endsWith(QStringLiteral("-arm64.dmg"), Qt::CaseInsensitive) ||
                            assetName.endsWith(QStringLiteral("-x86_64.dmg"),
                                               Qt::CaseInsensitive) ||
                            (!preferredSuffix.isEmpty() &&
                             (assetName.endsWith(QStringLiteral("-aarch64.AppImage"),
                                                 Qt::CaseInsensitive) ||
                              assetName.endsWith(QStringLiteral("-x86_64.AppImage"),
                                                 Qt::CaseInsensitive)));

                        if (fallbackUrl.isEmpty() && !isOtherArchAsset) {
                            fallbackUrl = assetObj["browser_download_url"].toString();
                            fallbackName = assetName;
                            fallbackDigest = assetObj["digest"].toString();
                            fallbackAsset = assetObj;
                        }
                    }
                }

                if (downloadUrl.isEmpty() && !fallbackUrl.isEmpty()) {
                    downloadUrl = fallbackUrl;
                    assetDigest = fallbackDigest;
                    selectedAsset = fallbackAsset;
                    qDebug() << "Found matching asset:" << fallbackName;
                }
            }

            // Fall back to the release page URL if no matching asset found
            if (downloadUrl.isEmpty()) {
                downloadUrl = releaseObj["html_url"].toString();
            }

            offerUpdate(tagName, downloadUrl, assetDigest, releaseObj["html_url"].toString(),
                        selectedAsset["name"].toString(),
                        selectedAsset["size"].toVariant().toLongLong(),
                        releaseObj["body"].toString());
            finishCheck(true);
        } else if (res > 0) {
            qDebug() << "Current version is newer than latest release";
            finishCheck(false);
        } else {
            qDebug() << "Current version matches latest release";
            m_ReleaseTag = tagName;
            if (m_ManualCheck)
                emit updateOffered(
                    { { "manual", true },
                      { "latest", true },
                      { "current", m_CurrentVersion.toString() },
                      { "page", releasePageUrl() },
                      { "notes", releaseObj["body"].toString().trimmed().left(8192) } });
            finishCheck(false);
        }
    } else {
        qWarning() << "Update checking failed:" << reply->error() << reply->errorString();
        reply->deleteLater();
        fail();
    }
}
