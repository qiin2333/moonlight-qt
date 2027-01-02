#pragma once

#include <QByteArray>
#include <QString>

namespace ClipboardIpc {

static constexpr int PROTOCOL_VERSION = 1;
static constexpr int MAX_LINE_BYTES = 1024 * 1024;

enum class MessageType
{
    Unknown,
    Configure,
    DropCommand,
    DropStatus,
    HostFrame,
    LocalFrame,
    Ready,
    Error,
    Stop,
    Ping,
    Pong,
};

struct HostConfig {
    QString address;
    quint16 httpsPort = 0;
    QByteArray serverCertPem;
    QByteArray clientCertPem;
    QByteArray clientKeyPem;
    // macOS-only preference passed from the main process: when false the
    // helper ignores host file offers instead of downloading them. Defaults
    // to true so older peers keep the historical behavior.
    bool fileSyncEnabled = true;
};

struct Message {
    MessageType type = MessageType::Unknown;
    quint32 sequence = 0;
    HostConfig config;
    QByteArray frame;
    QString code;
    QString text;
};

QByteArray encodeConfigure(quint32 sequence, const HostConfig& config);
QByteArray encodeDrop(MessageType type, quint32 configSequence, const QByteArray& data);
QByteArray encodeHostFrame(quint32 sequence, const QByteArray& frame);
QByteArray encodeLocalFrame(quint32 sequence, const QByteArray& frame);
QByteArray encodeReady(quint32 sequence);
QByteArray encodeError(quint32 sequence, const QString& code, const QString& text);
QByteArray encodeStop(quint32 sequence);
QByteArray encodePing(quint32 sequence);
QByteArray encodePong(quint32 sequence);

// Extract one complete bounded line. A partial line returns false without an error.
bool takeLine(QByteArray& buffer, QByteArray& line, QString& error);

bool decodeLine(const QByteArray& line, Message& outMessage, QString& outError);

}
