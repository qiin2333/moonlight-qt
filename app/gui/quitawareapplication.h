#pragma once

#include <QApplication>
#include <QEvent>
#include <QScopedValueRollback>

// Qt delivers QEvent::Quit to the application, which then closes its windows.
// Keep that close distinct from a user's ordinary window close (which can be
// redirected to the tray). Scope the flag to dispatch so a vetoed quit does
// not disable tray behavior for the rest of the process.
class QuitAwareApplication : public QApplication
{
public:
    using QApplication::QApplication;

    static bool isQuitRequested()
    {
        if (s_QuitRequested) {
            return true;
        }
#if QT_CONFIG(sessionmanager)
        auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
        return app && app->isSavingSession();
#else
        return false;
#endif
    }

protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Quit) {
            QScopedValueRollback<bool> quitRequested(s_QuitRequested, true);
            return QApplication::event(event);
        }
        return QApplication::event(event);
    }

private:
    static inline bool s_QuitRequested = false;
};
