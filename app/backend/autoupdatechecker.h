#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QNetworkAccessManager>
#include <QVersionNumber>
#include <QVariantMap>

#include "updatefeed.h"

class QNetworkReply;
class PortableUpdateInstaller;

class AutoUpdateChecker : public QObject
{
    Q_OBJECT
public:
    explicit AutoUpdateChecker(QObject* parent = nullptr);

    Q_INVOKABLE void start();
    Q_INVOKABLE bool supportsUpdateCheck() const;
    // Returns true only when a new check was started.
    Q_INVOKABLE bool checkForUpdates();
    // url 是不是可以直接交给应用内安装的安装包。发布页链接（没有摘要）走浏览器。
    Q_INVOKABLE bool canInstallUpdate(const QString& url) const;
    Q_INVOKABLE void installUpdate(QString url);
    Q_INVOKABLE bool cancelDownload();
    Q_INVOKABLE bool skipUpdate(const QString& version);
    Q_INVOKABLE void requestReleaseNotes(const QString& version);
    // 发布页。检查失败时界面引导用户到这里手动下载。
    Q_INVOKABLE QString releasePageUrl() const;

signals:
    void updateOffered(QVariantMap offer);
    void releaseNotesReady(QString version, QString notes);
    void downloadProgress(int percent);
    void verifying();
    void verified();
    void onUpdateCheckStarted();
    void onUpdateCheckFinished(bool updateAvailable);
    // reason 取 offline / timeout / rejected / server / invalid 之一
    void onUpdateCheckFailed(QString reason);
    void onUpdateAvailable(QString newVersion, QString url);
    // 这次的回答来自缓存：fetchedOn 是缓存的取回日期（yyyy-MM-dd）
    void onUpdateCheckUsedCache(QString fetchedOn);
    void onPortableUpdateStatusChanged(QString message);
    void onPortableUpdateFailed(QString message);

private slots:
    void handleUpdateCheckRequestFinished(QNetworkReply* reply);
    void handleManifestSucceeded(const UpdateFeed::Result& result, bool fromCache,
                                 const QDateTime& fetchedAt);
    void handleManifestFailed(UpdateFeed::FailureReason reason);

private:
    bool beginCheck(bool manual);
    void offerUpdate(const QString& version, const QString& url, const QString& digest,
                     const QString& page, const QString& name, qint64 size, const QString& notes);
    bool isPortableInstall() const;
    QString getExpectedAssetPrefix() const;
    QString getExpectedAssetSuffix() const;
    // 同一个后缀里再优先挑本机架构的资产（macOS DMG 和 Linux AppImage）。
    QString getPreferredAssetSuffix() const;
    QString getCurrentBuildArch() const;

    void startLegacyApiCheck();
    void finishCheck(bool updateAvailable);
    void failCheck(const QString& reason);

    QVersionNumber m_CurrentVersion;
    QNetworkAccessManager* m_Nam;
    PortableUpdateInstaller* m_PortableUpdateInstaller;
    UpdateFeed* m_UpdateFeed;
    bool m_UpdateCheckInProgress = false;
    bool m_ManualCheck = false;
    QString m_OfferedVersion;
    QString m_ReleaseTag;
    QNetworkReply* m_NotesReply = nullptr;
    // 一次检查（清单 + 可能的旧接口兜底）共用的总时限起点
    QElapsedTimer m_UpdateCheckClock;
    QString m_UpdateDownloadUrl;
    QString m_UpdateAssetDigest;
    // 清单源和旧接口共用 m_Nam；只有旧接口的回复在这个槽里处理
    QNetworkReply* m_LegacyReply = nullptr;
    // 旧 API 上次限流的重置时间：在那之前不再去撞
    QDateTime m_LegacyApiBlockedUntil;
};
