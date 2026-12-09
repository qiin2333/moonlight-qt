#pragma once

#include <algorithm>

namespace PlaybackVolume {
template <typename Sample> void apply(Sample* pcm, int count, int percent)
{
    if (percent >= 100)
        return;
    if (percent <= 0) {
        std::fill_n(pcm, count, Sample{});
        return;
    }
    const float gain = percent / 100.0f;
    for (int i = 0; i < count; ++i) {
        pcm[i] = static_cast<Sample>(pcm[i] * gain);
    }
}
}
