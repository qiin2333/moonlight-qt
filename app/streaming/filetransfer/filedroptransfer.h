#pragma once

#include "fileoffer.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkReply>
#include <QPointer>
#include <QTimer>

// Owned by one configured helper generation. Runs on the clipboard worker,
// never on the SDL event thread. Only status (no source paths) goes back.
class FileDropTransfer final : public QObject
{
public:
    FileDropTransfer(QNetworkAccessManager* network, const ClipboardSyncHostContext& host,
                     LocalFileOffers& clipboard, std::function<void(QByteArray)> notify);
    ~FileDropTransfer() override;
    void command(const QByteArray& data);
    bool owns(const QString& id) const { return !id.isEmpty() && id == m_Offer; }
    LocalFileOffers::Chunk read(const FilePull& pull);
    void trackUpload(QNetworkReply* reply);

private:
    enum class Operation
    {
        Capability,
        Create,
        Status,
        Cancel
    };
    void request(Operation op);
    void result(Operation op, int status, const QJsonObject& body);
    void publish(const QString& state, const QString& reason = {});
    void stopReading();
    void submit(const QJsonObject& caps);
    void update(const QJsonObject& body);

    QNetworkAccessManager* m_Network;
    ClipboardSyncHostContext m_Host;
    LocalFileOffers& m_Clipboard;
    std::function<void(QByteArray)> m_Notify;
    QPointer<QNetworkReply> m_Request;
    QList<QPointer<QNetworkReply>> m_Uploads;
    QTimer m_Timer;
    QString m_Offer, m_Job, m_Destination;
    QByteArray m_Body;
    QStringList m_Paths;
    QVector<LocalFileOffers::Item> m_Items;
    QVector<LocalFileOffers::Item> m_Snapshots;
    int m_LastIndex = -1;
    QVector<int> m_Rows;
    QJsonArray m_Status;
    QVector<quint64> m_Sent;
    bool m_Busy = false;
    bool m_Cancel = false;
    int m_Retry = -1;
    int m_Errors = 0;
};
