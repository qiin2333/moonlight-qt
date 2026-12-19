#pragma once

#include <QString>

class OverlayMenuPanel;

namespace SystemVolume {
struct State
{
    QString device;
    int percent = -1;
};

// A write is conditional on the observed device still being the default.
State queryOrSet(const QString& expectedDevice = {}, int percent = -1);
void attach(OverlayMenuPanel* panel);
}
