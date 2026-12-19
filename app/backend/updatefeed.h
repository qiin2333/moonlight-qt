#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QVersionNumber>

#include "updatemanifest.h"

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// 多源取清单、缓存读写和失败分类，对应 docs/update-feed-design.md 的 2.1/2.2。
//
// 流程：所有源并行请求；第一份验签通过的清单到达后再等一个宽限期收齐其余源，
// 取版本最高的那个；在线结果比缓存里的旧时继续用缓存；全部源出局才动缓存，
// 缓存也不能回答才报失败。验签和解析本身在 updatemanifest.h。
class UpdateFeed : public QObject
{
    Q_OBJECT
public:
    // 全部源出局时的原因，按设计稿 2.1 的顺序取第一条满足的。NotFound 不是失败：
    // 所有源都是 404/410 说明还没有清单，调用方应退回旧接口。
    enum class FailureReason
    {
        Offline,
        Timeout,
        Rejected,
        Server,
        Invalid,
        NotFound,
    };
    Q_ENUM(FailureReason)

    // 一份验签通过的清单里，本构建关心的内容
    struct Result
    {
        QVersionNumber version;
        QString notesUrl;
        UpdateManifest::Asset asset;
        // 版本比当前高，并且本机满足条目的 os_min
        bool updateAvailable = false;
    };

    // trustedKeys 是验签用的信任表，生产环境传 UpdateManifest::trustedKeys()。
    explicit UpdateFeed(QNetworkAccessManager* nam,
                        const QVector<UpdateManifest::TrustedKey>& trustedKeys,
                        const QString& userAgent, QObject* parent = nullptr);

    // 这个原因下退回旧接口也没用：断网或超时时旧接口同样不通。
    static bool isNetworkLayerFailure(UpdateFeed::FailureReason reason);

    // 开始一次检查。已有检查在跑时返回 false。结果只经信号给出。
    // osVersion 是当前系统版本（QSysInfo::productVersion()），用来判断条目的 os_min。
    bool fetch(const QVersionNumber& currentVersion, const QString& assetKey,
               const QString& osVersion = QString());

    // 测试钩子：换掉源列表、缩短计时。生产代码不要调。
    void setTimingAndSourcesForTest(const QStringList& sourceUrls, int totalDeadlineMs, int graceMs,
                                    int upToDateCacheTtlMs);

signals:
    // 拿到一份可用的回答。fromCache 为 true 时 fetchedAt 是这份缓存的取回时间，
    // 界面可以标注“截至某日”。
    void succeeded(const UpdateFeed::Result& result, bool fromCache, const QDateTime& fetchedAt);
    void failed(UpdateFeed::FailureReason reason);

private slots:
    void handleSourceFinished();

private:
    struct SourceState
    {
        QNetworkReply* reply = nullptr;
        // 回合结束时这个源的归类
        enum Kind
        {
            Pending,
            Valid,
            Invalid,
            Missing,
            Rejected,
            Server,
            Network,
            TimedOut,
            Cancelled,
            SkippedRateLimited,
        } kind = Pending;
        UpdateManifest::Manifest manifest;
        // 验签通过的那份信封原文，进缓存用
        QByteArray envelope;
    };

    // 读出来的缓存；valid 为 false 时其余字段不保证有内容
    struct CachedManifest
    {
        UpdateManifest::Manifest manifest;
        QDateTime fetchedAt;
        bool valid = false;
    };

    void startGraceTimer();
    void decide();
    void tryToDecide();
    UpdateFeed::FailureReason classifyFailure() const;

    // 缓存存的是验签通过的信封原文；读出时会按当前信任表和 assetKey 重新验签解析
    CachedManifest loadCache() const;
    void storeCache(const QByteArray& envelope) const;
    Result toResult(const UpdateManifest::Manifest& manifest) const;
    // 缓存能回答这次检查时发出 succeeded 并返回 true
    bool answerFromCache(const CachedManifest& cached);
    void abortSource(int index);

    QNetworkAccessManager* m_Nam;
    QVector<UpdateManifest::TrustedKey> m_TrustedKeys;
    QString m_UserAgent;
    QVector<SourceState> m_Sources;
    QStringList m_SourceUrls;
    QTimer* m_DeadlineTimer = nullptr;
    QTimer* m_GraceTimer = nullptr;
    bool m_GraceElapsed = false;
    bool m_Decided = false;
    int m_TotalDeadlineMs = 15000;
    int m_GraceMs = 1000;
    int m_UpToDateCacheTtlMs = 7 * 24 * 3600 * 1000;
    QVersionNumber m_CurrentVersion;
    QString m_AssetKey;
    QString m_OsVersion;
    // 403/429 之后到这个时间为止不再请求这个源（内存态，不持久化）
    QHash<QString, QDateTime> m_RetryNotBefore;
};
