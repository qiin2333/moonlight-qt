#include "../../app/streaming/audio/playbackvolume.h"
#include <array>
#include <cstdio>

template <typename Sample> bool check(std::array<Sample, 8> frame, std::array<Sample, 8> half)
{
    const auto original = frame;
    PlaybackVolume::apply(frame.data(), 8, 100);
    if (frame != original)
        return false;
    PlaybackVolume::apply(frame.data(), 8, 50);
    if (frame != half)
        return false;
    // Only samples produced by the decoder may be written (a short final frame).
    PlaybackVolume::apply(frame.data(), 6, 0);
    return frame == std::array<Sample, 8>{ 0, 0, 0, 0, 0, 0, half[6], half[7] };
}

int main()
{
    if (!check<short>({ -32768, 32767, -3, 3, -1, 0, 30000, -30000 },
                      { -16384, 16383, -1, 1, 0, 0, 15000, -15000 }) ||
        !check<float>({ -1, 1, -0.75f, 0.5f, -0.25f, 0, 0.125f, 0.25f },
                      { -0.5f, 0.5f, -0.375f, 0.25f, -0.125f, 0, 0.0625f, 0.125f })) {
        std::fputs("Unexpected PCM gain or write outside decoded frames\n", stderr);
        return 1;
    }
    return 0;
}
