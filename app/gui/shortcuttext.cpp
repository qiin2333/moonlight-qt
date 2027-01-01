#include "gui/shortcuttext.h"

#include "settings/streamingpreferences.h"

QKeySequence ShortcutText::forwardedSequence(Qt::Key key)
{
    const StreamingPreferences* prefs = StreamingPreferences::get();
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    return forwardedSequence(key, prefs->swapWinAltKeys, prefs->macKeyMappingEnabled,
                              prefs->macWindowsKeys);
#else
    return forwardedSequence(key, prefs->swapWinAltKeys);
#endif
}
