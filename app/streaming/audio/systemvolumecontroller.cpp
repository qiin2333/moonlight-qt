#include "systemvolume.h"
#include "../video/overlaymenupanel.h"
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace SystemVolume {
// Serialize queries and writes off the event loop. Keep only the most recent
// drag position and never replay it against a newly selected output device.
class Controller : public QObject
{
public:
    explicit Controller(OverlayMenuPanel* panel) : QObject(panel), panel(panel)
    {
        timer.setInterval(800);
        connect(&timer, &QTimer::timeout, this, [this] {
            if (!this->panel->volumePageVisible())
                timer.stop();
            else
                start();
        });
        connect(panel, &OverlayMenuPanel::volumePageOpened, this, [this] {
            timer.start();
            start();
        });
        connect(panel, &OverlayMenuPanel::systemVolumeRequested, this, [this](int value) {
            pending = value;
            start();
        });
        connect(&watcher, &QFutureWatcher<State>::finished, this, [this] {
            const State result = watcher.result();
            if (result.device != device) {
                pending = -1;
                this->panel->setSystemVolume(-1); // cancel any drag targeting the old endpoint
            }
            device = result.device;
            this->panel->setSystemVolumeBusy(false);
            if (pending >= 0)
                start();
            else
                this->panel->setSystemVolume(result.percent);
        });
    }

private:
    void start()
    {
        if (panel->systemVolumeBusy())
            return;
        panel->setSystemVolumeBusy(true);
        const QString target = device;
        const int value = pending;
        pending = -1;
        watcher.setFuture(QtConcurrent::run([target, value] { return queryOrSet(target, value); }));
    }
    OverlayMenuPanel* panel;
    QTimer timer;
    QFutureWatcher<State> watcher;
    QString device;
    int pending = -1;
};

void attach(OverlayMenuPanel* panel)
{
    new Controller(panel);
}
}
