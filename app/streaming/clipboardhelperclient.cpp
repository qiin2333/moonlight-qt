#include "clipboardhelperclient.h"

#include "backend/identitymanager.h"
#include "backend/nvcomputer.h"
#include "clipboardipc.h"
#ifdef Q_OS_MACOS
#include "settings/streamingpreferences.h"
#endif

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QMutexLocker>
#include <QProcess>
#include <QProcessEnvironment>

#include <SDL.h>

#include <Limelight.h>

ClipboardHelperClient::ClipboardHelperClient(NvComputer* computer, QObject* parent)
    : QObject(parent),
      m_Computer(computer),
      m_Process(nullptr),
      m_Enabled(false),
      m_Disabled(false),
      m_StopRequested(false),
      m_HelperReady(false),
      m_ConfigSequence(0),
      m_NextSequence(1),
      m_NextRestartTicks(0),
      m_RestartAttempts(0),
      m_DroppedInboundFrames(0)
{
}

ClipboardHelperClient::~ClipboardHelperClient()
{
    stop();
}

void ClipboardHelperClient::start()
{
    if (m_Enabled) {
        return;
    }

    m_Enabled = true;
    m_Disabled = false;
    m_StopRequested = false;
    m_RestartAttempts = 0;
    m_NextRestartTicks = 0;
    m_HelperPath = findHelperExecutable();
    if (m_HelperPath.isEmpty()) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper executable not found; clipboard sync disabled");
        m_Disabled = true;
        return;
    }

    startProcess();
}

bool ClipboardHelperClient::startProcess()
{
    if (!m_Enabled || m_Disabled || m_Process != nullptr) {
        return false;
    }

    m_Process = new QProcess(this);
    m_Process->setProgram(m_HelperPath);
    m_Process->setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_LINUX
    // The windowless helper needs data-control for background Wayland clipboard access.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString key = QStringLiteral("QT_WAYLAND_USE_DATA_CONTROL");
    if (!env.contains(key)) {
        env.insert(key, QStringLiteral("1"));
    }
    m_Process->setProcessEnvironment(env);
#endif
    m_Process->start();
    if (!m_Process->waitForStarted(2000)) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper failed to start: %s",
                    m_Process->errorString().toUtf8().constData());
        delete m_Process;
        m_Process = nullptr;
        scheduleRestart("start failed");
        return false;
    }

    m_HelperReady = false;
    m_StdoutBuffer.clear();
    m_StderrBuffer.clear();
    m_StdinBuffer.clear();
    m_ConfigSentTicks = m_LastResponseTicks = m_LastPingTicks = SDL_GetTicks();
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                "Clipboard helper started: %s",
                m_HelperPath.toUtf8().constData());

    sendCurrentConfig();
    return true;
}

void ClipboardHelperClient::stop()
{
    m_Enabled = false;
    m_StopRequested = true;
    m_HelperReady = false;
    m_NextRestartTicks = 0;

    if (m_Process == nullptr) {
        return;
    }

    if (m_Process->state() != QProcess::NotRunning) {
        writeLine(ClipboardIpc::encodeStop(nextSequence()));
        flushProcessInput();
        if (m_Process != nullptr) {
            m_Process->closeWriteChannel();
        }
        if (m_Process != nullptr && !m_Process->waitForFinished(1000)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Clipboard helper did not exit cleanly; killing it");
            m_Process->kill();
            m_Process->waitForFinished(1000);
        }
    }

    if (m_Process != nullptr) {
        delete m_Process;
        m_Process = nullptr;
    }
}

void ClipboardHelperClient::updateHostContext()
{
    if (!m_Enabled || m_Disabled || m_Process == nullptr ||
            m_Process->state() == QProcess::NotRunning) {
        return;
    }

    sendCurrentConfig();
}

void ClipboardHelperClient::handleIncomingFrame(const char* data, int length)
{
    if (data == nullptr || length <= 0) {
        return;
    }

    QMutexLocker locker(&m_InboundMutex);
    if (m_InboundFrames.size() >= MAX_QUEUED_HOST_FRAMES) {
        m_InboundFrames.dequeue();
        m_DroppedInboundFrames++;
    }
    m_InboundFrames.enqueue(QByteArray(data, length));
}

void ClipboardHelperClient::processPendingMessages()
{
    if (m_Process == nullptr) {
        maybeRestart();
        return;
    }

    if (m_Process->state() == QProcess::NotRunning) {
        readHelperOutput();
        readHelperErrors();
        // Invalid trailing output may have already destroyed the process.
        if (m_Process == nullptr) {
            return;
        }
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper exited: exitCode=%d error=%s",
                    m_Process->exitCode(),
                    m_Process->errorString().toUtf8().constData());
        delete m_Process;
        m_Process = nullptr;
        m_HelperReady = false;
        m_StdinBuffer.clear();
        if (!m_StopRequested) {
            scheduleRestart("unexpected exit");
        }
        return;
    }

    if (!flushProcessInput()) {
        return;
    }

    m_Process->waitForReadyRead(0);
    readHelperOutput();
    readHelperErrors();
    if (m_Process == nullptr) {
        return;
    }
    const quint32 now = SDL_GetTicks();
    if (SDL_TICKS_PASSED(now, m_LastResponseTicks + 30000) ||
        (!m_HelperReady && SDL_TICKS_PASSED(now, m_ConfigSentTicks + 30000))) {
        restartHelper("helper response timeout");
        return;
    }
    if (SDL_TICKS_PASSED(now, m_LastPingTicks + 5000)) {
        m_LastPingTicks = now;
        if (!writeLine(ClipboardIpc::encodePing(nextSequence()))) {
            return;
        }
    }
    if (m_HelperReady) {
        flushQueuedHostFrames();
    }
}

#ifdef Q_OS_WIN
bool ClipboardHelperClient::sendDropCommand(const QByteArray& command)
{
    if (!m_HelperReady)
        return false;
    const auto line = ClipboardIpc::encodeDrop(ClipboardIpc::MessageType::DropCommand,
                                               m_ConfigSequence, command);
    return line.size() <= ClipboardIpc::MAX_LINE_BYTES && writeLine(line);
}
#endif

bool ClipboardHelperClient::isRunning() const
{
    return m_Process != nullptr && m_Process->state() != QProcess::NotRunning;
}

void ClipboardHelperClient::scheduleRestart(const char* reason)
{
    m_HelperReady = false;
    if (!m_Enabled || m_Disabled || m_StopRequested) {
        return;
    }

    if (m_RestartAttempts >= MAX_RESTART_ATTEMPTS) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper disabled after %d restart attempts (%s)",
                    m_RestartAttempts,
                    reason);
        m_Disabled = true;
        return;
    }

    m_RestartAttempts++;
    m_NextRestartTicks = SDL_GetTicks() + RESTART_DELAY_MS;
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "Clipboard helper will restart after %s (attempt %d/%d)",
                reason,
                m_RestartAttempts,
                MAX_RESTART_ATTEMPTS);
}

void ClipboardHelperClient::maybeRestart()
{
    if (!m_Enabled || m_Disabled || m_StopRequested || m_HelperPath.isEmpty()) {
        return;
    }

    if (m_NextRestartTicks == 0 || SDL_TICKS_PASSED(SDL_GetTicks(), m_NextRestartTicks)) {
        m_NextRestartTicks = 0;
        startProcess();
    }
}

QString ClipboardHelperClient::findHelperExecutable() const
{
#ifdef Q_OS_WIN
    const QString helperName = QStringLiteral("moonlight-clipboard-helper.exe");
#else
    const QString helperName = QStringLiteral("moonlight-clipboard-helper");
#endif

    QString envPath = QString::fromLocal8Bit(qgetenv("MOONLIGHT_CLIPBOARD_HELPER"));
    if (!envPath.isEmpty() && QFileInfo::exists(envPath)) {
        return envPath;
    }

    const QString appDir = QCoreApplication::applicationDirPath();
    // On macOS the helper ships as its own LSUIElement bundle nested under
    // Contents/Helpers, so Launch Services never gives it a Dock icon. The
    // bare-executable paths below remain for older installs and dev builds.
    // (Contents/Resources was only ever used within this PR, so it needs no
    // fallback candidate.)
    QStringList candidates;
#ifndef Q_OS_WIN
    // Windows keeps the helper next to the main executable; the macOS bundle
    // layouts below can never exist there.
    const QString helperBundleExecutable =
        QStringLiteral("moonlight-clipboard-helper.app/Contents/MacOS/") + helperName;
    candidates << QDir(appDir).filePath(QStringLiteral("../Helpers/") + helperBundleExecutable);
    // Dev builds run from <build>/app/Moonlight.app/Contents/MacOS, so the
    // qmake clipboard-helper output directory is four parents up. qmake may
    // also nest the bundle under release/ or debug/ with debug_and_release.
    const QString devBundleBase = QStringLiteral("../../../../clipboard-helper/");
    candidates << QDir(appDir).filePath(devBundleBase + helperBundleExecutable)
               << QDir(appDir).filePath(devBundleBase + QStringLiteral("release/") +
                                        helperBundleExecutable)
               << QDir(appDir).filePath(devBundleBase + QStringLiteral("debug/") +
                                        helperBundleExecutable);
#endif
    candidates << QDir(appDir).filePath(helperName)
               << QDir(appDir).filePath(QStringLiteral("../clipboard-helper/release/") + helperName)
               << QDir(appDir).filePath(QStringLiteral("../clipboard-helper/debug/") + helperName)
               << QDir(appDir).filePath(QStringLiteral("../clipboard-helper/") + helperName)
               << QDir(appDir).filePath(QStringLiteral("../../clipboard-helper/release/") +
                                        helperName)
               << QDir(appDir).filePath(QStringLiteral("../../clipboard-helper/debug/") +
                                        helperName)
               << QDir(appDir).filePath(QStringLiteral("../../clipboard-helper/") + helperName)
               << QDir(QDir::currentPath()).filePath(helperName);

    for (const QString& candidate : candidates) {
        const QString cleanPath = QDir::cleanPath(candidate);
        if (QFileInfo::exists(cleanPath)) {
            return cleanPath;
        }
    }

    return QString();
}

bool ClipboardHelperClient::sendCurrentConfig()
{
    ClipboardIpc::HostConfig config;
    if (m_Computer != nullptr) {
        config.address = m_Computer->activeAddress.address();
        config.httpsPort = m_Computer->activeHttpsPort;
        config.serverCertPem = m_Computer->serverCert.toPem();
    }

    IdentityManager* identity = IdentityManager::get();
    if (identity != nullptr) {
        config.clientCertPem = identity->getCertificate();
        config.clientKeyPem = identity->getPrivateKey();
    }

#ifdef Q_OS_MACOS
    // macOS-only toggle: host file copies are offered as downloads here, so
    // the user can opt out. Other platforms keep file sync enabled.
    if (StreamingPreferences* prefs = StreamingPreferences::get()) {
        config.fileSyncEnabled = prefs->fileClipboardSyncEnabled;
    }
#endif

    if (config.address.isEmpty() || config.httpsPort == 0 ||
            config.serverCertPem.isEmpty() ||
            config.clientCertPem.isEmpty() ||
            config.clientKeyPem.isEmpty()) {
        SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                     "Clipboard helper config is not available yet");
        return false;
    }

    m_HelperReady = false;
    m_ConfigSequence = nextSequence();
#ifdef Q_OS_WIN
    m_DropStatus.clear();
#endif
    m_ConfigSentTicks = SDL_GetTicks();
    return writeLine(ClipboardIpc::encodeConfigure(m_ConfigSequence, config));
}

void ClipboardHelperClient::flushQueuedHostFrames()
{
    QQueue<QByteArray> frames;
    int droppedFrames = 0;
    {
        QMutexLocker locker(&m_InboundMutex);
        qSwap(frames, m_InboundFrames);
        droppedFrames = m_DroppedInboundFrames;
        m_DroppedInboundFrames = 0;
    }

    if (droppedFrames != 0) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Dropped %d queued clipboard frames while helper was busy",
                    droppedFrames);
    }

    while (!frames.isEmpty()) {
        if (!writeLine(ClipboardIpc::encodeHostFrame(nextSequence(), frames.dequeue()))) {
            return;
        }
    }
}

void ClipboardHelperClient::readHelperOutput()
{
    if (m_Process == nullptr) {
        return;
    }

    m_StdoutBuffer += m_Process->readAllStandardOutput();
    QByteArray line;
    QString error;
    while (ClipboardIpc::takeLine(m_StdoutBuffer, line, error)) {
        processProtocolLine(line);
        if (m_Process == nullptr) {
            return;
        }
    }
    if (!error.isEmpty()) {
        handleProtocolError(error);
    }
}

void ClipboardHelperClient::readHelperErrors()
{
    if (m_Process == nullptr) {
        return;
    }

    m_StderrBuffer += m_Process->readAllStandardError();
    if (m_StderrBuffer.size() > ClipboardIpc::MAX_LINE_BYTES) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper stderr line exceeded protocol limit; discarding buffered stderr");
        m_StderrBuffer.clear();
        return;
    }

    int newlineIndex = -1;
    while ((newlineIndex = m_StderrBuffer.indexOf('\n')) >= 0) {
        QByteArray line = m_StderrBuffer.left(newlineIndex);
        m_StderrBuffer.remove(0, newlineIndex + 1);
        while (line.endsWith('\r')) {
            line.chop(1);
        }
        if (!line.isEmpty()) {
            logHelperStderrLine(line);
        }
    }
}

void ClipboardHelperClient::logHelperStderrLine(const QByteArray& line)
{
    if (line.startsWith("ClipboardSync WARN:")) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper: %s",
                    line.constData());
        return;
    }

    if (line.startsWith("ClipboardSync INFO:")) {
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper: %s",
                    line.constData());
        return;
    }

    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "Clipboard helper: %s",
                 line.constData());
}

void ClipboardHelperClient::processProtocolLine(const QByteArray& line)
{
    ClipboardIpc::Message message;
    QString error;
    if (!ClipboardIpc::decodeLine(line, message, error)) {
        handleProtocolError(error);
        return;
    }
    m_LastResponseTicks = SDL_GetTicks();
    if (message.type == ClipboardIpc::MessageType::Pong) {
        return;
    }

    if (message.type == ClipboardIpc::MessageType::Ready) {
        if (message.sequence != m_ConfigSequence) {
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "Clipboard helper READY for stale config sequence %u",
                         message.sequence);
            return;
        }
        m_HelperReady = true;
        SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "Clipboard helper is ready");
        return;
    }

#ifdef Q_OS_WIN
    if (message.type == ClipboardIpc::MessageType::DropStatus) {
        if (m_HelperReady && message.sequence == m_ConfigSequence)
            m_DropStatus = message.frame;
        return;
    }
#endif
    if (message.type == ClipboardIpc::MessageType::LocalFrame) {
        if (!m_HelperReady) {
            return;
        }
        int rc = LiSendClipboardData(message.frame.constData(), message.frame.size());
        if (rc != 0) {
            SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                         "LiSendClipboardData(helper, %d bytes) -> %d",
                         static_cast<int>(message.frame.size()),
                         rc);
        }
        return;
    }

    if (message.type == ClipboardIpc::MessageType::Error) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper error [%s]: %s",
                    message.code.toUtf8().constData(),
                    message.text.toUtf8().constData());
        return;
    }

    SDL_LogDebug(SDL_LOG_CATEGORY_APPLICATION,
                 "Clipboard helper sent unexpected message type");
}

void ClipboardHelperClient::handleProtocolError(const QString& error)
{
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                "Clipboard helper protocol error: %s",
                error.toUtf8().constData());
    restartHelper("protocol error");
}

void ClipboardHelperClient::restartHelper(const char* reason)
{
    m_HelperReady = false;
    m_StdoutBuffer.clear();
    m_StderrBuffer.clear();
    m_StdinBuffer.clear();

    if (m_Process != nullptr) {
        if (m_Process->state() != QProcess::NotRunning) {
            m_Process->kill();
            m_Process->waitForFinished(1000);
        }
        delete m_Process;
        m_Process = nullptr;
    }

    scheduleRestart(reason);
}

bool ClipboardHelperClient::flushProcessInput()
{
    if (m_Process == nullptr || m_Process->state() == QProcess::NotRunning) {
        return false;
    }

    while (!m_StdinBuffer.isEmpty()) {
        qint64 written = m_Process->write(m_StdinBuffer.constData(), m_StdinBuffer.size());
        if (written < 0) {
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                        "Clipboard helper pipe write failed: %s",
                        m_Process->errorString().toUtf8().constData());
            restartHelper("pipe write failed");
            return false;
        }

        if (written == 0) {
            break;
        }

        m_StdinBuffer.remove(0, static_cast<int>(written));
    }

    m_Process->waitForBytesWritten(0);
    return true;
}

bool ClipboardHelperClient::writeLine(const QByteArray& line)
{
    if (m_Process == nullptr || m_Process->state() == QProcess::NotRunning) {
        return false;
    }

    QByteArray out = line;
    out.append('\n');
    if (m_Process->bytesToWrite() + m_StdinBuffer.size() + out.size() > MAX_PENDING_STDIN_BYTES) {
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "Clipboard helper stdin backlog exceeded protocol limit");
        restartHelper("pipe backlog exceeded");
        return false;
    }

    m_StdinBuffer.append(out);
    return flushProcessInput();
}

quint32 ClipboardHelperClient::nextSequence()
{
    if (m_NextSequence == 0) {
        m_NextSequence = 1;
    }
    return m_NextSequence++;
}
