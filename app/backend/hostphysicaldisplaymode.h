#pragma once

// Stored in each host's QSettings entry. Keep the numeric values stable.
enum class HostPhysicalDisplayMode
{
    FollowHost = 0,
    ScreenOff = 1,
    PrivacyImage = 2,
};

inline HostPhysicalDisplayMode hostPhysicalDisplayModeFromInt(int value)
{
    switch (value) {
    case static_cast<int>(HostPhysicalDisplayMode::ScreenOff):
        return HostPhysicalDisplayMode::ScreenOff;
    case static_cast<int>(HostPhysicalDisplayMode::PrivacyImage):
        return HostPhysicalDisplayMode::PrivacyImage;
    default:
        return HostPhysicalDisplayMode::FollowHost;
    }
}
