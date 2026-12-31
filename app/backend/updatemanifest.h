#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

// 签名更新清单（moonlight-vplus-update.json）的验签、解析和选包。
//
// 这里不碰网络和磁盘：信任表和平台都由调用方传入，任何系统上都能测到全部分支。
// 取流、缓存和降级在 updatefeed.h。
namespace UpdateManifest {
// 客户端认识的清单格式主版本。更高的主版本直接拒绝，同一主版本里多出来的字段忽略。
const int kSchema = 1;

// 一份清单只有几 KB。超过这个大小的信封不解析，取流时也不再往下缓冲。
const int kMaxEnvelopeBytes = 256 * 1024;

// 按 key_id 选出的验签证书。
struct TrustedKey
{
    QString keyId;
    QString certificatePem;
};

struct Asset
{
    // 小写十六进制，不带 "sha256:" 前缀
    QString sha256;
    QString url;
    // 可选：这个包要求的最低系统版本，发布脚本默认不填
    QString osMin;
    QString name;
    qint64 size = 0;
};

struct Manifest
{
    QString version;
    QString notesUrl;
    // 本平台的安装包。清单里没有这个平台的条目时 url 为空，调用方改用 notesUrl。
    Asset asset;
};

enum class Status
{
    Valid,
    // 不是合法的信封或 payload，或者主版本不认识
    Malformed,
    // key_id 不在信任表里，或者它的证书读不出来
    UntrustedKey,
    // 验签失败
    BadSignature,
};

// 编进客户端的信任表，从 Qt 资源读取。
QVector<TrustedKey> trustedKeys();

// 当前构建对应的平台名，取不到时为空。
QString platformForThisBuild();

// 这个构建在清单里该用的条目名。
//
// platform 取 "windows" / "macos" / "linux" / "steamlink"，arch 取
// QSysInfo::buildCpuArchitecture()。清单里没有这种构建的包时返回空。
QString assetKeyFor(const QString& platform, const QString& arch, bool portableInstall);

// 验签并解析一份清单。valid 时 manifest 被填成本平台看到的内容。
Status parse(const QByteArray& envelope, const QVector<TrustedKey>& trustedKeys,
             const QString& assetKey, Manifest& manifest);

// 条目的 os_min 是否满足。osVersion 是当前系统版本（QSysInfo::productVersion()），
// 取不到时按满足处理：宁可照常提示，也不让用户一直收不到更新。
bool osMeetsMinimum(const QString& osMin, const QString& osVersion);
} // namespace UpdateManifest
