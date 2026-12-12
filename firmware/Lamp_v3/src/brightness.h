#pragma once

#include "scenes.h"

#include <algorithm>
#include <cstdint>

namespace lamp {

// Software estimate of the light-producing RGB load only. This excludes the
// LEDs' idle current and the controller, and is not a USB current measurement.
constexpr unsigned kChannelMa = 20;
constexpr unsigned kScaleUnit = 255 * 256;

struct PixelScale {
    unsigned gain;
    // Carry the rounding error across pixels of the same colour. A dense
    // frame at low gain would otherwise round every single channel to zero.
    unsigned red = kScaleUnit / 2, green = kScaleUnit / 2, blue = kScaleUnit / 2;

    uint8_t channel(uint8_t value, unsigned& remainder) const {
        const unsigned scaled = value * gain + remainder;
        remainder = scaled % kScaleUnit;
        return static_cast<uint8_t>(scaled / kScaleUnit);
    }

    Rgb apply(Rgb pixel) {
        return {channel(pixel.r, red), channel(pixel.g, green), channel(pixel.b, blue)};
    }
};

class BrightnessLimiter {
public:
    constexpr BrightnessLimiter(uint8_t maximum, unsigned ledMa)
        : maximumGain(maximum * 256u),
          // Reserve two RGB units for rounding the three channel totals.
          budget(std::max(2u, ledMa * 255 / kChannelMa) - 2) {}

    PixelScale prepare(const Frame& frame, MatrixSize size, uint8_t requested) {
        const unsigned count = sideLength(size) * sideLength(size);
        unsigned sum = 0;
        for (unsigned i = 0; i < count; ++i) sum += frame[i].r + frame[i].g + frame[i].b;

        // Attack immediately, release slowly to preserve the envelope of
        // pulses. Never average away a spike on a scene or palette change.
        peak = std::max(sum, peak - (peak + 44) / 45);
        unsigned fullScale = maximumGain;
        if (peak) {
            const uint64_t allowed = static_cast<uint64_t>(budget) * kScaleUnit / peak;
            if (allowed < fullScale) fullScale = static_cast<unsigned>(allowed);
        }

        // Ramp from black at boot. Apply the user's full 1..255 range AFTER
        // choosing the limit, so 50% and 100% stay distinct under load.
        constexpr unsigned step = 8;
        if (requested > level) level = std::min<unsigned>(requested, level + step);
        else level -= std::min<unsigned>(step, level - requested);
        return {fullScale * level / 255};
    }

private:
    const unsigned maximumGain;
    const unsigned budget;
    unsigned peak = 0;
    unsigned level = 0;
};

}  // namespace lamp
