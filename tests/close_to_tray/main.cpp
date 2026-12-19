#include "../../app/gui/quitawareapplication.h"

#include <QDebug>
#include <QTimer>
#include <QWidget>

// QApplication closes widget windows on Qt versions that may skip bare QWindow instances.
class CloseWindow : public QWidget
{
public:
    bool allowQuit = false;
    bool sawQuit = false;

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Close) {
            sawQuit = QuitAwareApplication::isQuitRequested();
            if (!sawQuit || !allowQuit) {
                event->ignore();
                return true;
            }
        }
        return QWidget::event(event);
    }
};

int main(int argc, char** argv)
{
    QuitAwareApplication app(argc, argv);
    CloseWindow window;
    window.show();

    // Ordinary window close can be vetoed without marking an application quit.
    if (window.close() || window.sawQuit || !window.isVisible()) {
        qCritical("Ordinary close was not distinguished from application quit");
        return 1;
    }

    // If a different close policy vetoes application quit, the guard must reset.
    QEvent quitEvent(QEvent::Quit);
    QCoreApplication::sendEvent(&app, &quitEvent);
    if (quitEvent.isAccepted() || !window.sawQuit || QuitAwareApplication::isQuitRequested() ||
        !window.isVisible()) {
        qCritical("Vetoed application quit did not reset its scope");
        return 1;
    }

    // A real application quit must pass the close handler and end the event loop.
    window.allowQuit = true;
    QTimer::singleShot(0, &app, &QCoreApplication::quit);
    QTimer::singleShot(5000, &app, []() { QCoreApplication::exit(1); });
    const int result = app.exec();
    if (result != 0 || !window.sawQuit || window.isVisible() ||
        QuitAwareApplication::isQuitRequested()) {
        qCritical("Application quit did not close the window");
        return 1;
    }

    return 0;
}
