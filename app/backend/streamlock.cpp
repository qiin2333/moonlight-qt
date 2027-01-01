#include "streamlock.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFutureWatcher>
#include <QLockFile>
#include <QSettings>
#include <QtConcurrent/QtConcurrentRun>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <utility>

namespace {
constexpr int SaltSize = 16;
constexpr int DigestSize = 32;
constexpr int Iterations = 600000;
const QByteArray Prefix("pbkdf2-sha256:600000:");
const QByteArray Unreadable("unreadable");

QString keyFor(const QString& uuid)
{
    const auto digest = QCryptographicHash::hash(uuid.toUtf8(), QCryptographicHash::Sha256);
    return QStringLiteral("streamLocks/") + QString::fromLatin1(digest.toHex());
}

QByteArray readRecord(QSettings& settings, const QString& key)
{
    settings.setFallbacksEnabled(false);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        return Unreadable;
    if (!settings.contains(key))
        return {};
    const auto record = settings.value(key).toByteArray();
    // A damaged entry must still require authorization, but a new PIN
    // pairing can clear it if the settings store itself is accessible.
    return record.isEmpty() ? QByteArray("invalid") : record;
}

QByteArray readRecord(const QString& key)
{
    QSettings settings;
    return readRecord(settings, key);
}

// Compare and replace under a process-wide and cross-instance lock. Never let
// a stale password dialog overwrite a password changed in another window.
bool replaceRecord(const QString& key, const QByteArray& expected, const QByteArray& value,
                   int waitMs = 0)
{
    QSettings settings;
    const auto id =
        QCryptographicHash::hash(settings.fileName().toUtf8(), QCryptographicHash::Sha256);
    QLockFile guard(
        QDir::temp().filePath("moonlight-stream-lock-" + QString::fromLatin1(id.toHex())));
    if (!guard.tryLock(waitMs) || expected == Unreadable || readRecord(settings, key) != expected)
        return false;
    auto write = [&](const QByteArray& record) {
        if (record.isEmpty())
            settings.remove(key);
        else
            settings.setValue(key, record);
        settings.sync();
    };
    write(value);
    if (settings.status() == QSettings::NoError)
        return true;
    // QSettings shares unsaved changes between instances.
    write(expected);
    return false;
}

QByteArray derive(const QString& text, const QByteArray& salt)
{
    auto password = text.toUtf8();
    QByteArray digest(DigestSize, Qt::Uninitialized);
    const int ok = PKCS5_PBKDF2_HMAC(password.constData(), password.size(),
                                     reinterpret_cast<const unsigned char*>(salt.constData()),
                                     salt.size(), Iterations, EVP_sha256(), DigestSize,
                                     reinterpret_cast<unsigned char*>(digest.data()));
    OPENSSL_cleanse(password.data(), password.size());
    return ok == 1 ? digest : QByteArray();
}

struct Result
{
    QString error;
    QByteArray replacement;
};

bool matchesDigest(const char* actual, const char* expected)
{
#ifdef STEAM_LINK
    // The Steam Link SDK predates CRYPTO_memcmp. Always examine all bytes
    // and keep the compiler from replacing the loop with an early exit.
    volatile unsigned int difference = 0;
    for (int i = 0; i < DigestSize; ++i)
        difference = difference | static_cast<unsigned char>(actual[i] ^ expected[i]);
    return difference == 0;
#else
    return CRYPTO_memcmp(actual, expected, DigestSize) == 0;
#endif
}

Result checkPassword(const QByteArray& record, const QString& password, const QString& replacement)
{
    if (!record.isEmpty()) {
        if (!record.startsWith(Prefix) || record.size() != Prefix.size() + SaltSize + DigestSize)
            return { "storage", {} };
        const auto digest = derive(password, record.mid(Prefix.size(), SaltSize));
        if (digest.isEmpty())
            return { "storage", {} };
        if (!matchesDigest(digest.constData(), record.constData() + Prefix.size() + SaltSize))
            return { "incorrect", {} };
    }
    if (replacement.isEmpty())
        return {};
    QByteArray salt(SaltSize, Qt::Uninitialized);
    if (RAND_bytes(reinterpret_cast<unsigned char*>(salt.data()), SaltSize) != 1)
        return { "storage", {} };
    const auto digest = derive(replacement, salt);
    if (digest.isEmpty())
        return { "storage", {} };
    return { {}, Prefix + salt + digest };
}
}

StreamLock::StreamLock(QString uuid, QString name, QObject* parent)
    : QObject(parent), m_Key(keyFor(uuid)), m_Name(std::move(name))
{
}

bool StreamLock::locked() const
{
    return !readRecord(m_Key).isEmpty();
}

bool StreamLock::authorized() const
{
    const auto record = readRecord(m_Key);
    return record.isEmpty() || record == m_Approval;
}

void StreamLock::inheritApproval(const StreamLock& source)
{
    if (source.m_Key == m_Key)
        m_Approval = source.m_Approval;
}

bool StreamLock::resetAfterPairing(const QString& uuid)
{
    const auto key = keyFor(uuid);
    const auto record = readRecord(key);
    // Pairing runs on a worker. Allow a concurrent settings write to finish,
    // but never clear a password that changed while waiting for the lock.
    return record.isEmpty() || replaceRecord(key, record, {}, 1500);
}

QString StreamLock::resetWarning()
{
    return tr("Pairing succeeded, but the stream password could not be reset. Close other "
              "Moonlight windows and check that you can save settings. Then unpair this device "
              "on the host and pair again using a PIN in Moonlight.");
}

void StreamLock::unlock(const QString& password)
{
    submit(Action::Unlock, password, {});
}

void StreamLock::disable(const QString& current)
{
    submit(Action::Disable, current, {});
}

void StreamLock::updatePassword(const QString& current, const QString& replacement)
{
    submit(Action::Save, current, replacement);
}

void StreamLock::submit(Action action, const QString& current, const QString& replacement)
{
    if (m_Busy)
        return;
    const auto record = readRecord(m_Key);
    const bool creating = action == Action::Save && current.isEmpty();
    if (record.isEmpty() != creating || (action == Action::Save && replacement.isEmpty())) {
        emit finished("changed");
        return;
    }
    m_Busy = true;
    emit busyChanged();
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, action, record] {
        const auto result = watcher->result();
        watcher->deleteLater();
        auto error = result.error;
        if (error.isEmpty()) {
            if (action == Action::Unlock) {
                if (readRecord(m_Key) == record)
                    m_Approval = record;
                else
                    error = "changed";
            } else if (!replaceRecord(m_Key, record, result.replacement)) {
                error = "storage";
            }
        }
        m_Busy = false;
        emit busyChanged();
        emit finished(error);
    });
    watcher->setFuture(QtConcurrent::run(
        [record, current, replacement] { return checkPassword(record, current, replacement); }));
}
