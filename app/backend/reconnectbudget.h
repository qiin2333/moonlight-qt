#pragma once

#include <QDeadlineTimer>
#include <QEventLoop>
#include <QTimer>
#include <atomic>

// Owned by the reconnect loop and borrowed by its worker until join.
class ReconnectBudget
{
public:
    explicit ReconnectBudget(int ms) : deadline(ms, Qt::PreciseTimer) {}
    qint64 remainingMs() const { return deadline.remainingTime(); }
    void cancel() { cancelled.store(true); }
    bool stopped() const { return cancelled.load() || deadline.hasExpired(); }

    void waitForRequest(QEventLoop& loop) const
    {
        // The reply and its event loop belong to the worker, not the UI thread.
        QTimer check;
        QObject::connect(&check, &QTimer::timeout, &loop, [&] {
            if (stopped()) {
                loop.quit();
            }
        });
        check.start(25);
        if (!stopped()) {
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        }
    }

private:
    const QDeadlineTimer deadline;
    std::atomic_bool cancelled{ false };
};
