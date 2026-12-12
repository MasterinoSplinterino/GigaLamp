#pragma once

#include "scenes.h"

#include <algorithm>
#include <cstdint>

namespace lamp {

// Software estimate of the light-producing RGB load only. This excludes the
// LEDs' idle current and the controller, and is not a USB current measurement.
constexpr unsigned kChannelMa = 20;
constexpr unsigned kScaleUnit = 255 * 256;

// A wash must stay uniform even at the lowest PWM levels. Round every
// instance of the same colour identically, independent of position and time.
struct PixelScale {
    unsigned gain;

    Rgb apply(Rgb pixel) const {
        const auto channel = [this](unsigned value) {
            return static_cast<uint8_t>((value * gain + kScaleUnit / 2) / kScaleUnit);
        };
        return {channel(pixel.r), channel(pixel.g), channel(pixel.b)};
    }
};

class BrightnessLimiter {
public:
    constexpr BrightnessLimiter(uint8_t maximum, unsigned ledMa)
        : maximumGain(maximum * 256u),
          budget(ledMa * 255 / kChannelMa) {}

    // Both diagnostic patterns use the same per-pixel value, calculated as
    // if the entire matrix were lit. No fading or peak history.
    PixelScale prepareTest(Rgb color, MatrixSize size, uint8_t requested) {
        const unsigned count = sideLength(size) * sideLength(size);
        const unsigned brightest = std::max({color.r, color.g, color.b});
        peak = 0;
        level = 0;
        if (!brightest || !requested) return {0};
        unsigned lo = 0, hi = maximumGain + 1;
        while (hi - lo > 1) {
            const unsigned mid = (lo + hi) / 2;
            const auto p = PixelScale{mid}.apply(color);
            if (count * (p.r + p.g + p.b) <= budget) lo = mid;
            else hi = mid;
        }
        return {mapLevel(lo, requested, brightest)};
    }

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
        PixelScale scale{mapLevel(fullScale, level, 255)};
        // Nearest rounding can add up to half a step on each RGB channel.
        // Skip the exact check only if the entire rounding margin fits.
        const unsigned margin = 3 * count / 2;
        if (budget >= margin && uint64_t(sum) * scale.gain <= uint64_t(budget - margin) * kScaleUnit) {
            return scale;
        }
        const auto fits = [&](unsigned gain) {
            const PixelScale candidate{gain};
            unsigned total = 0;
            for (unsigned i = 0; i < count; ++i) {
                const auto p = candidate.apply(frame[i]);
                total += p.r + p.g + p.b;
            }
            return total <= budget;
        };
        if (!fits(scale.gain)) {
            unsigned lo = 0, hi = scale.gain;
            while (hi - lo > 1) {
                const unsigned mid = (lo + hi) / 2;
                if (fits(mid)) lo = mid;
                else hi = mid;
            }
            scale.gain = lo;
        }
        return scale;
    }

private:
    // Reserve the first PWM step at the bottom of the slider instead of
    // clipping a long range of low settings to that same step.
    static unsigned mapLevel(unsigned limit, unsigned value, unsigned brightest) {
        if (!value) return 0;
        const unsigned first = std::min(limit, (kScaleUnit + brightest / 2) / brightest);
        return first + (limit - first) * (value - 1) / 254;
    }

    const unsigned maximumGain;
    const unsigned budget;
    unsigned peak = 0;
    unsigned level = 0;
};

}  // namespace lamp
