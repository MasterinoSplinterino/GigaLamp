#pragma once

#include "scenes.h"

#include <algorithm>
#include <cstdint>

namespace lamp {

// Software estimate of the light-producing RGB load only. This excludes the
// LEDs' idle current and the controller, and is not a USB current measurement.
constexpr unsigned kChannelMa = 20;
constexpr unsigned kScaleUnit = 255 * 256;

// A fixed Bayer threshold per logical pixel. Sharing it across RGB keeps
// equal channels equal and preserves their order, even at one PWM step.
template<unsigned Side>
constexpr auto makeThresholds() {
    std::array<uint16_t, Side * Side> table{};
    for (unsigned i = 0; i < table.size(); ++i) {
        unsigned rank = 0;
        for (unsigned bit = 1; bit < Side; bit <<= 1) {
            const unsigned x = !!((i % Side) & bit), y = !!((i / Side) & bit);
            rank = 4 * rank + 2 * (x ^ y) + y;
        }
        table[i] = (2 * rank + 1) * kScaleUnit / (2 * Side * Side);
    }
    return table;
}
inline constexpr auto thresholds8 = makeThresholds<8>();
inline constexpr auto thresholds16 = makeThresholds<16>();

struct PixelScale {
    unsigned gain;
    const uint16_t* thresholds;

    Rgb apply(Rgb pixel, unsigned index) const {
        const unsigned bias = thresholds ? thresholds[index] : kScaleUnit / 2;
        const auto channel = [this, bias](unsigned value) {
            return static_cast<uint8_t>((value * gain + bias) / kScaleUnit);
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
    // if the entire matrix were lit. No Bayer pattern, fading or peak history.
    PixelScale prepareTest(Rgb color, MatrixSize size, uint8_t requested) {
        const unsigned count = sideLength(size) * sideLength(size);
        const unsigned brightest = std::max({color.r, color.g, color.b});
        peak = 0;
        level = 0;
        if (!brightest || !requested) return {0, nullptr};
        const unsigned minimum = (kScaleUnit / 2 + brightest - 1) / brightest;
        unsigned lo = 0, hi = maximumGain + 1;
        while (hi - lo > 1) {
            const unsigned mid = (lo + hi) / 2;
            const auto p = PixelScale{mid, nullptr}.apply(color, 0);
            if (count * (p.r + p.g + p.b) <= budget) lo = mid;
            else hi = mid;
        }
        return {std::min(lo, std::max(minimum, lo * requested / 255)), nullptr};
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
        PixelScale scale{fullScale * level / 255,
                         size == MatrixSize::Side8 ? thresholds8.data() : thresholds16.data()};
        // The sum of the biases is at most half a step per channel. When
        // close to the limit check actual quantized output, not just gain.
        const unsigned margin = 3 * count / 2;
        if (budget >= margin && uint64_t(sum) * scale.gain <= uint64_t(budget - margin) * kScaleUnit) {
            return scale;
        }
        const auto fits = [&](unsigned gain) {
            const PixelScale candidate{gain, scale.thresholds};
            unsigned total = 0;
            for (unsigned i = 0; i < count; ++i) {
                const auto p = candidate.apply(frame[i], i);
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
    const unsigned maximumGain;
    const unsigned budget;
    unsigned peak = 0;
    unsigned level = 0;
};

}  // namespace lamp
