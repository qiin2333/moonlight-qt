#pragma once
#include <QJsonArray>
#include <QString>

// One collector per streaming loop. The SDL caller owns the event string.
struct StreamFileDrop
{
    QJsonArray paths;
    enum Event
    {
        Begin,
        File,
        Text,
        Complete
    };
    quint32 window = 0;
    quint32 generation = 0;
    bool discard = false;

    QJsonArray take(Event type, quint32 source, quint32 current, quint32 ready,
                    const QString& path = {})
    {
        if (!current || current != source || !ready || type == Text ||
            (window && (window != current || generation != ready))) {
            discard = true;
            paths = {};
        }
        if (type == Complete) {
            const auto result = discard ? QJsonArray() : paths;
            *this = {};
            return result;
        }
        if (type == Begin && current && source == current && ready)
            *this = {};
        if (!discard) {
            window = current;
            generation = ready;
            if (!path.isEmpty() && paths.size() <= 100)
                paths.append(path);
        }
        return {};
    }
};
