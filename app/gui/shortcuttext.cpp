#include "gui/shortcuttext.h"

#include "settings/streamingpreferences.h"

QString ShortcutText::streamingForwarded(Qt::Key key)
{
    const StreamingPreferences* prefs = StreamingPreferences::get();
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    return streamingForwarded(key, prefs->swapWinAltKeys, prefs->macKeyMappingEnabled,
                              prefs->macWindowsKeys);
#else
    return streamingForwarded(key, prefs->swapWinAltKeys);
#endif
}
