#include "backend/updatemanifest.h"
#include "backend/updateprompt.h"
#include <QTemporaryDir>

#include "testsupport.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QOperatingSystemVersion>
#include <QSysInfo>
#include <QTextStream>

namespace {

using namespace ManifestTest;

using Status = UpdateManifest::Status;
using Manifest = UpdateManifest::Manifest;

bool require(bool condition, const QString& message, QTextStream& err)
{
    if (!condition) {
        err << "FAIL: " << message << '\n';
    }
    return condition;
}

// 包在 release 里的下载地址
QString downloadUrlFor(const QString& name)
{
    return QStringLiteral("https://github.com/qiin2333/moonlight-qt/releases/download/v6.5.12/") +
           name;
}

QJsonObject assetObject(const QString& name = QString::fromLatin1(kMacAsset))
{
    return QJsonObject{
        { "name", name },
        { "size", 107939906 },
        { "sha256", QString(64, QLatin1Char('a')) },
        { "url", downloadUrlFor(name) },
    };
}

QJsonObject payloadObject()
{
    return QJsonObject{
        { "schema", 1 },
        { "version", "6.5.12" },
        { "published_at", "2026-12-03T06:29:14Z" },
        { "notes_url", "https://github.com/qiin2333/moonlight-qt/releases/tag/v6.5.12" },
        { "assets", QJsonObject{ { "macos-universal", assetObject() } } },
    };
}

// release-script-manifest.json 是 scripts/build-update-manifest.py 用 fixtures/ 里的
// 测试密钥签出来的：发布工具怎么签，客户端就必须怎么验。
bool testReleaseScriptFixture(QTextStream& err)
{
    const QVector<UpdateManifest::TrustedKey> trust = trustTable();
    const QByteArray envelope = fixture("release-script-manifest.json");
    Manifest manifest;
    bool ok = require(UpdateManifest::parse(envelope, trust, "macos-universal", manifest) ==
                          Status::Valid,
                      QStringLiteral("the release script's manifest must verify"), err);
    if (!ok) {
        return false;
    }

    // fixture 里的包内容是 sha256(文件名) 重复 257 次
    const QByteArray content =
        QCryptographicHash::hash(QByteArray(kMacAsset), QCryptographicHash::Sha256).repeated(257);
    ok &= require(manifest.version == QStringLiteral("6.5.12"),
                  QStringLiteral("manifest version: %1").arg(manifest.version), err);
    ok &= require(manifest.notesUrl ==
                      "https://github.com/qiin2333/moonlight-qt/releases/tag/v6.5.12",
                  QStringLiteral("manifest notes_url: %1").arg(manifest.notesUrl), err);
    ok &= require(
        manifest.asset.sha256 ==
                QString::fromLatin1(
                    QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex()) &&
            manifest.asset.url == downloadUrlFor(QString::fromLatin1(kMacAsset)) &&
            manifest.asset.name == QString::fromLatin1(kMacAsset) &&
            manifest.asset.size == content.size() && manifest.asset.osMin.isEmpty(),
        QStringLiteral("macOS package does not match the release script's payload"), err);

    struct Row
    {
        const char* assetKey;
        const char* name;
    };
    const Row rows[] = {
        { "win-x86_64-portable", "Moonlight-VPlus-Portable-x64-6.5.12.zip" },
        { "win-aarch64-portable", "Moonlight-VPlus-Portable-arm64-6.5.12.zip" },
        { "linux-aarch64-appimage", "Moonlight-VPlus-6.5.12-aarch64.AppImage" },
        { "steamlink", "Moonlight-VPlus-SteamLink-6.5.12.zip" },
    };
    for (const Row& row : rows) {
        Manifest other;
        ok &=
            require(UpdateManifest::parse(envelope, trust, row.assetKey, other) == Status::Valid &&
                        other.asset.url == downloadUrlFor(QString::fromLatin1(row.name)),
                    QStringLiteral("asset %1 must select %2").arg(row.assetKey, row.name), err);
    }

    // 清单里没有这个平台的包：清单本身仍然有效，由调用方改用发布页。
    Manifest withoutAsset;
    ok &=
        require(UpdateManifest::parse(envelope, trust, "win-aarch64-setup", withoutAsset) ==
                        Status::Valid &&
                    withoutAsset.asset.url.isEmpty() && withoutAsset.notesUrl == manifest.notesUrl,
                QStringLiteral("a platform without a package falls back to the release page"), err);
    return ok;
}

bool testAssetKeys(QTextStream& err)
{
    struct Row
    {
        const char* platform;
        const char* arch;
        bool portable;
        const char* expected;
    };
    const Row rows[] = {
        { "windows", "x86_64", true, "win-x86_64-portable" },
        { "windows", "x86_64", false, "win-x86_64-setup" },
        { "windows", "arm64", true, "win-aarch64-portable" },
        // ARM64 Windows 只有便携版，安装版也指向同一个包。
        { "windows", "arm64", false, "win-aarch64-portable" },
        { "windows", "i386", true, "" },
        { "macos", "arm64", false, "macos-universal" },
        { "macos", "x86_64", true, "macos-universal" },
        { "linux", "x86_64", false, "linux-x86_64-appimage" },
        { "linux", "aarch64", false, "linux-aarch64-appimage" },
        { "linux", "arm64", false, "linux-aarch64-appimage" },
        { "linux", "arm", false, "" },
        { "steamlink", "armv7l", false, "steamlink" },
        { "", "x86_64", false, "" },
    };

    bool ok = true;
    for (const Row& row : rows) {
        const QString key = UpdateManifest::assetKeyFor(
            QString::fromLatin1(row.platform), QString::fromLatin1(row.arch), row.portable);
        ok &= require(key == QLatin1String(row.expected),
                      QStringLiteral("asset key for %1/%2 (portable=%3) is %4, expected %5")
                          .arg(row.platform, row.arch)
                          .arg(row.portable)
                          .arg(key, QString::fromLatin1(row.expected)),
                      err);
    }

    // 这个构建要能给自己选出一个条目；没有平台名（比如未定义 APP_IMAGE 的
    // 本地 Linux 构建）时，按约定选不出条目。
    const QString platform = UpdateManifest::platformForThisBuild();
    const QString ownKey =
        UpdateManifest::assetKeyFor(platform, QSysInfo::buildCpuArchitecture(), false);
    if (platform.isEmpty()) {
        ok &= require(ownKey.isEmpty(),
                      QStringLiteral("a build without a platform selects no package"), err);
    } else {
        ok &= require(!ownKey.isEmpty(),
                      QStringLiteral("this build can find its own package in a manifest"), err);
    }
    return ok;
}

bool testSignatureIsRequired(QTextStream& err)
{
    const QVector<UpdateManifest::TrustedKey> trust = trustTable();
    const QByteArray payload = payloadBytes(payloadObject());
    const QByteArray signature = signWith("signing-key.pem", payload);
    Manifest manifest;
    bool ok = require(!signature.isEmpty(), QStringLiteral("test signing key must sign"), err);

    // payload 签完再改一个字符：版本号换成 6.5.13
    QByteArray editedPayload = payload;
    editedPayload.replace(QByteArray("\"6.5.12\""), QByteArray("\"6.5.13\""));

    QByteArray flipped = signature;
    flipped[flipped.size() / 2] = static_cast<char>(flipped[flipped.size() / 2] ^ 0x5a);

    struct Row
    {
        const char* description;
        QByteArray envelope;
    };
    const Row rows[] = {
        { "a payload edited after signing", envelope(editedPayload, kKeyId, signature) },
        { "the same content serialized differently",
          envelope(QJsonDocument(payloadObject()).toJson(QJsonDocument::Indented), kKeyId,
                   signature) },
        { "a flipped signature byte", envelope(payload, kKeyId, flipped) },
        { "a truncated signature", envelope(payload, kKeyId, signature.left(16)) },
        { "another key under a trusted key_id",
          envelope(payload, kKeyId, signWith("other-key.pem", payload)) },
    };
    for (const Row& row : rows) {
        ok &= require(UpdateManifest::parse(row.envelope, trust, "macos-universal", manifest) ==
                          Status::BadSignature,
                      QStringLiteral("%1 must fail the signature check").arg(row.description), err);
    }

    // 证书读不出来不等于验签失败：那是密钥表坏了，排查时要分得清。
    const QVector<UpdateManifest::TrustedKey> brokenTable = {
        { QString::fromLatin1(kKeyId), QString() },
        { QString::fromLatin1(kOtherKeyId), QStringLiteral("not a certificate") },
    };
    for (const UpdateManifest::TrustedKey& broken : brokenTable) {
        const QVector<UpdateManifest::TrustedKey> table = { broken };
        ok &=
            require(UpdateManifest::parse(signedPayload(payloadObject()), table, "macos-universal",
                                          manifest) == Status::UntrustedKey,
                    QStringLiteral("an unloadable certificate must be reported as untrusted"), err);
    }
    return ok;
}

bool testKeySelection(QTextStream& err)
{
    const QVector<UpdateManifest::TrustedKey> trust = trustTable();
    Manifest manifest;
    bool ok =
        require(UpdateManifest::parse(signedPayload(payloadObject(), kKeyId, "signing-key.pem"),
                                      trust, "macos-universal", manifest) == Status::Valid,
                QStringLiteral("a manifest signed by the first key verifies"), err);
    ok &=
        require(UpdateManifest::parse(signedPayload(payloadObject(), kOtherKeyId, "other-key.pem"),
                                      trust, "macos-universal", manifest) == Status::Valid,
                QStringLiteral("a manifest signed by the second key verifies"), err);
    ok &= require(
        UpdateManifest::parse(signedPayload(payloadObject(), "qt-update-1999", "signing-key.pem"),
                              trust, "macos-universal", manifest) == Status::UntrustedKey,
        QStringLiteral("an unknown key_id is rejected"), err);

    const QVector<UpdateManifest::TrustedKey> emptyTable;
    ok &= require(UpdateManifest::parse(signedPayload(payloadObject()), emptyTable,
                                        "macos-universal", manifest) == Status::UntrustedKey,
                  QStringLiteral("an empty trust table rejects everything"), err);

    // 编进客户端的信任表：一个条目，指向仓库里那张公钥证书。
    const QVector<UpdateManifest::TrustedKey> builtIn = UpdateManifest::trustedKeys();
    ok &= require(builtIn.size() == 1 && builtIn.at(0).keyId == QLatin1String(kKeyId) &&
                      !builtIn.at(0).certificatePem.isEmpty(),
                  QStringLiteral("the embedded trust table has the release key"), err);
    // 测试密钥签的清单必须被内置证书拒掉 —— 而且是「验签失败」而不是「证书读不出来」，
    // 这说明内置的那张证书确实能当 RSA 公钥用。
    ok &= require(UpdateManifest::parse(signedPayload(payloadObject()), builtIn, "macos-universal",
                                        manifest) == Status::BadSignature,
                  QStringLiteral("the embedded certificate must be a usable RSA key"), err);
    return ok;
}

bool testMalformedEnvelopes(QTextStream& err)
{
    const QVector<UpdateManifest::TrustedKey> trust = trustTable();
    const QByteArray payload = payloadBytes(payloadObject());
    const QByteArray signature = signWith("signing-key.pem", payload);
    Manifest manifest;
    bool ok = true;

    struct Row
    {
        const char* description;
        QByteArray envelope;
    };
    const Row rows[] = {
        { "empty", QByteArray() },
        { "not JSON", "latest version is 6.5.12" },
        { "a JSON array", QByteArray("[]") },
        { "no payload field",
          QJsonDocument(QJsonObject{ { "key_id", kKeyId },
                                     { "signature", QString::fromLatin1(signature.toBase64()) } })
              .toJson(QJsonDocument::Compact) },
        { "no signature field",
          QJsonDocument(QJsonObject{ { "key_id", kKeyId },
                                     { "payload", QString::fromLatin1(payload.toBase64()) } })
              .toJson(QJsonDocument::Compact) },
        { "no key_id field",
          QJsonDocument(QJsonObject{ { "payload", QString::fromLatin1(payload.toBase64()) },
                                     { "signature", QString::fromLatin1(signature.toBase64()) } })
              .toJson(QJsonDocument::Compact) },
        { "an empty signature", envelope(payload, kKeyId, QByteArray()) },
        { "a numeric key_id",
          QJsonDocument(QJsonObject{ { "key_id", 1 },
                                     { "payload", QString::fromLatin1(payload.toBase64()) },
                                     { "signature", QString::fromLatin1(signature.toBase64()) } })
              .toJson(QJsonDocument::Compact) },
        { "payload that is not base64",
          QJsonDocument(QJsonObject{ { "key_id", kKeyId },
                                     { "payload", QStringLiteral("%%% not base64 %%%") },
                                     { "signature", QString::fromLatin1(signature.toBase64()) } })
              .toJson(QJsonDocument::Compact) },
        { "payload with line breaks",
          QJsonDocument(QJsonObject{ { "key_id", kKeyId },
                                     { "payload", QString::fromLatin1(payload.toBase64()) +
                                                      QStringLiteral("\r\n") },
                                     { "signature", QString::fromLatin1(signature.toBase64()) } })
              .toJson(QJsonDocument::Compact) },
        { "signed bytes that are not JSON",
          envelope(QByteArray("<html>gateway error</html>"), kKeyId,
                   signWith("signing-key.pem", QByteArray("<html>gateway error</html>"))) },
        { "an oversized envelope", QByteArray(300 * 1024, ' ') },
    };
    for (const Row& row : rows) {
        ok &= require(UpdateManifest::parse(row.envelope, trust, "macos-universal", manifest) ==
                          Status::Malformed,
                      QStringLiteral("%1 must be rejected as malformed").arg(row.description), err);
    }
    return ok;
}

bool expectStatus(const QString& description, const QJsonObject& payload, Status expected,
                  QTextStream& err, Manifest& manifest)
{
    const Status status =
        UpdateManifest::parse(signedPayload(payload), trustTable(), "macos-universal", manifest);
    return require(status == expected,
                   QStringLiteral("%1: status is %2, expected %3")
                       .arg(description)
                       .arg(static_cast<int>(status))
                       .arg(static_cast<int>(expected)),
                   err);
}

QJsonObject withTopField(const QJsonObject& base, const char* field, const QJsonValue& value)
{
    QJsonObject payload = base;
    payload.insert(QLatin1String(field), value);
    return payload;
}

QJsonObject withoutTopField(const QJsonObject& base, const char* field)
{
    QJsonObject payload = base;
    payload.remove(QLatin1String(field));
    return payload;
}

bool testPayloadValidation(QTextStream& err)
{
    const QJsonObject base = payloadObject();
    Manifest manifest;
    bool ok = true;

    // schema
    ok &= expectStatus("a missing schema", withoutTopField(base, "schema"), Status::Malformed, err,
                       manifest);
    ok &=
        expectStatus("schema 2", withTopField(base, "schema", 2), Status::Malformed, err, manifest);
    ok &= expectStatus("a string schema", withTopField(base, "schema", "1"), Status::Malformed, err,
                       manifest);
    ok &=
        expectStatus("schema 0", withTopField(base, "schema", 0), Status::Malformed, err, manifest);

    // version
    ok &= expectStatus("a missing version", withoutTopField(base, "version"), Status::Malformed,
                       err, manifest);
    ok &= expectStatus("a two-part version", withTopField(base, "version", "6.5"),
                       Status::Malformed, err, manifest);
    ok &= expectStatus("a garbage version", withTopField(base, "version", "latest"),
                       Status::Malformed, err, manifest);
    ok &= expectStatus("a numeric version", withTopField(base, "version", 6.5), Status::Malformed,
                       err, manifest);

    // notes_url
    ok &= expectStatus("a missing notes_url", withoutTopField(base, "notes_url"), Status::Malformed,
                       err, manifest);
    ok &= expectStatus("a plain-http notes_url",
                       withTopField(base, "notes_url",
                                    "http://github.com/qiin2333/moonlight-qt/releases/tag/v6.5.12"),
                       Status::Malformed, err, manifest);
    ok &= expectStatus("a notes_url without a host",
                       withTopField(base, "notes_url", "https:///releases/tag/v6.5.12"),
                       Status::Malformed, err, manifest);

    // published_at
    ok &= expectStatus("a numeric published_at", withTopField(base, "published_at", 42),
                       Status::Malformed, err, manifest);
    QJsonObject undated = base;
    undated.remove("published_at");
    ok &= expectStatus("a missing published_at", undated, Status::Valid, err, manifest);

    // assets
    ok &= expectStatus("missing assets", withoutTopField(base, "assets"), Status::Malformed, err,
                       manifest);
    ok &= expectStatus("assets as an array", withTopField(base, "assets", QJsonArray{}),
                       Status::Malformed, err, manifest);
    ok &= expectStatus("empty assets", withTopField(base, "assets", QJsonObject{}),
                       Status::Malformed, err, manifest);

    // 条目
    ok &= expectStatus(
        "an entry that is not an object",
        withTopField(base, "assets", QJsonObject{ { "macos-universal", "Moonlight.dmg" } }),
        Status::Malformed, err, manifest);
    const struct
    {
        const char* field;
        QJsonValue value;
    } badFields[] = {
        { "sha256", QString(64, QLatin1Char('A')) },
        { "sha256", QString(63, QLatin1Char('a')) },
        { "sha256", QString(64, QLatin1Char('g')) },
        { "size", 0 },
        { "size", -1 },
        { "size", 1.5 },
        { "size", "107939906" },
        { "url", "http://github.com/qiin2333/moonlight-qt/releases/download/v6.5.12/x.dmg" },
        { "url", "https:///x.dmg" },
        { "url", "Moonlight-VPlus-6.5.12-universal.dmg" },
        { "name", "" },
        { "os_min", "fourteen" },
        { "os_min", QJsonValue(QJsonValue::Null) },
        // 四段（比如带 UBR 的 10.0.22631.1）客户端比较不了，按格式错误拒绝
        { "os_min", "10.0.22631.1" },
    };
    for (const auto& badField : badFields) {
        QJsonObject asset = assetObject();
        asset.insert(QLatin1String(badField.field), badField.value);
        const QString description =
            QStringLiteral("an entry with %1=%2").arg(badField.field, badField.value.toString());
        ok &= expectStatus(
            description, withTopField(base, "assets", QJsonObject{ { "macos-universal", asset } }),
            Status::Malformed, err, manifest);
    }

    // os_min 是可选的合法版本串
    QJsonObject capped = assetObject();
    capped.insert("os_min", "15.0");
    ok &= expectStatus("an entry with a valid os_min",
                       withTopField(base, "assets", QJsonObject{ { "macos-universal", capped } }),
                       Status::Valid, err, manifest);
    ok &= require(manifest.asset.osMin == QStringLiteral("15.0"),
                  QStringLiteral("os_min is parsed: %1").arg(manifest.asset.osMin), err);
    ok &= require(!UpdateManifest::osMeetsMinimum(manifest.asset.osMin, QStringLiteral("14.5")) &&
                      UpdateManifest::osMeetsMinimum(manifest.asset.osMin, QStringLiteral("15.1")),
                  QStringLiteral("os_min decides whether the update is offered"), err);
    // 单段 os_min（Windows 的 "10"/"11"）也是合法写法
    QJsonObject singleSegment = assetObject();
    singleSegment.insert("os_min", "11");
    ok &= expectStatus(
        "an entry with a single-segment os_min",
        withTopField(base, "assets", QJsonObject{ { "macos-universal", singleSegment } }),
        Status::Valid, err, manifest);
    ok &= require(manifest.asset.osMin == QStringLiteral("11"),
                  QStringLiteral("a single-segment os_min is parsed"), err);
    // 带 build 号的三段写法是客户端能比较的上限
    QJsonObject withBuild = assetObject();
    withBuild.insert("os_min", "10.0.22631");
    ok &=
        expectStatus("an entry with a three-segment os_min",
                     withTopField(base, "assets", QJsonObject{ { "macos-universal", withBuild } }),
                     Status::Valid, err, manifest);
    ok &= require(manifest.asset.osMin == QStringLiteral("10.0.22631"),
                  QStringLiteral("a three-segment os_min is parsed"), err);
    ok &= require(UpdateManifest::osMeetsMinimum(QStringLiteral(""), QStringLiteral("14.5")) &&
                      UpdateManifest::osMeetsMinimum(QStringLiteral("14.0"), QStringLiteral("")),
                  QStringLiteral("an empty os_min or unknown OS version never blocks"), err);
    // Windows 11 的 productVersion() 是 "11"，清单里可能写 "11.0"：尾零不改变比较结果
    ok &=
        require(UpdateManifest::osMeetsMinimum(QStringLiteral("11.0"), QStringLiteral("11")) &&
                    UpdateManifest::osMeetsMinimum(QStringLiteral("11"), QStringLiteral("11.0")) &&
                    !UpdateManifest::osMeetsMinimum(QStringLiteral("12.0"), QStringLiteral("11")),
                QStringLiteral("trailing zero segments do not change the comparison"), err);
    // 系统版本探测不到（QSysInfo 可能返回 "unknown"）时放行
    ok &= require(UpdateManifest::osMeetsMinimum(QStringLiteral("15.0"), QStringLiteral("unknown")),
                  QStringLiteral("an unparseable OS version never blocks"), err);
#if defined(Q_OS_WIN32)
    // Windows 上 os_min 可以写 build 号：按 RtlGetVersion 的 10.0.<build> 比较
    const QOperatingSystemVersion windows = QOperatingSystemVersion::current();
    ok &= require(
        UpdateManifest::osMeetsMinimum(QStringLiteral("10.0.%1").arg(windows.microVersion()),
                                       QSysInfo::productVersion()) &&
            !UpdateManifest::osMeetsMinimum(
                QStringLiteral("10.0.%1").arg(windows.microVersion() + 1),
                QSysInfo::productVersion()),
        QStringLiteral("build-number os_min compares against the Windows build"), err);
#endif

    // 别的条目坏了，整份清单也不采信
    QJsonObject oneBadEntry = payloadObject();
    QJsonObject assets = oneBadEntry.value("assets").toObject();
    assets.insert("steamlink", QJsonObject{ { "name", "Moonlight-VPlus-SteamLink-6.5.12.zip" } });
    oneBadEntry.insert("assets", assets);
    ok &= expectStatus("one broken entry among good ones", oneBadEntry, Status::Malformed, err,
                       manifest);

    // 不认识的条目和字段忽略
    QJsonObject extended = payloadObject();
    extended.insert("channel", "stable");
    extended.insert("rollout", 50);
    QJsonObject extendedAsset = assetObject();
    extendedAsset.insert("sha512", "zzz");
    extendedAsset.insert("mirrors", QJsonArray{ "https://mirror.example/moonlight.dmg" });
    extended.insert(
        "assets",
        QJsonObject{ { "macos-universal", extendedAsset },
                     { "future-platform", assetObject(QStringLiteral("Moonlight-Future.zip")) } });
    QJsonObject extendedEnvelope = QJsonDocument::fromJson(signedPayload(extended)).object();
    extendedEnvelope.insert("generated_by", "ci");
    ok &= require(
        UpdateManifest::parse(QJsonDocument(extendedEnvelope).toJson(QJsonDocument::Compact),
                              trustTable(), "macos-universal", manifest) == Status::Valid &&
            manifest.asset.url == downloadUrlFor(QString::fromLatin1(kMacAsset)) &&
            manifest.asset.sha256 == assetObject().value("sha256").toString() &&
            manifest.asset.osMin.isEmpty(),
        QStringLiteral("unknown fields and entries must be ignored, known ones intact"), err);
    return ok;
}

} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QTextStream err(stderr);
    bool ok = true;

    QTemporaryDir temp;
    if (!temp.isValid())
        return 1;
    const auto path = temp.filePath("updates.ini");
    {
        QSettings settings(path, QSettings::IniFormat);
        ok &= require(UpdatePrompt::shouldShow(settings, "6.7.0", false) &&
                          UpdatePrompt::skip(settings, "6.7.0"),
                      "skip offered version", err);
    }
    QSettings saved(path, QSettings::IniFormat);
    ok &=
        require(!UpdatePrompt::shouldShow(saved, "v6.7.0", false) &&
                    UpdatePrompt::shouldShow(saved, "6.7.0", true) &&
                    UpdatePrompt::shouldShow(saved, "6.7.1", false),
                "skip survives restart and does not suppress manual checks or newer versions", err);
    ok &= testReleaseScriptFixture(err);
    const QString page = QStringLiteral("https://github.com/qiin2333/moonlight-qt/releases/tag/");
    ok &= require(UpdatePrompt::releaseTag("6.7.0", page + "6.7.0?view=1") == "6.7.0" &&
                      UpdatePrompt::releaseTag("6.7.0", page + "v6.7.0") == "v6.7.0" &&
                      UpdatePrompt::releaseTag("6.7.0", page + "6.6.9") == "v6.7.0",
                  "release notes preserve the published tag without accepting a different version",
                  err);
    ok &= testAssetKeys(err);
    ok &= testSignatureIsRequired(err);
    ok &= testKeySelection(err);
    ok &= testMalformedEnvelopes(err);
    ok &= testPayloadValidation(err);

    if (ok) {
        QTextStream(stdout) << "update_manifest=passed\n";
    }
    return ok ? 0 : 1;
}
