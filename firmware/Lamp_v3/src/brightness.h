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

// A stable, evenly spread switching order. Each 2x2 block contributes one
// pixel per quarter, with a different permutation in neighbouring blocks.
template<unsigned Side>
constexpr auto transitionOrder() {
    std::array<uint8_t, Side * Side> order{};
    for (unsigned i = 0; i < order.size(); ++i) {
        unsigned rank = 0;
        for (unsigned x = i % Side, y = i / Side, n = Side; n > 1; x >>= 1, y >>= 1, n >>= 1) {
            const unsigned block = (y / 2 * n / 2 + x / 2) * 0x9e3779b9u;
            const unsigned quadrant = (x & 1) | ((y & 1) << 1);
            rank = 4 * rank + (quadrant ^ (block >> 30));
        }
        order[i] = rank;
    }
    return order;
}
inline constexpr auto transitionOrder8 = transitionOrder<8>();
inline constexpr auto transitionOrder16 = transitionOrder<16>();

class BrightnessLimiter {
public:
    constexpr BrightnessLimiter(uint8_t maximum, unsigned ledMa, uint8_t initial = 64)
        : maximumGain(maximum * 256u),
          budget(ledMa * 255 / kChannelMa),
          level(ledMa ? 0 : std::min(initial, maximum)) {}

    // Both diagnostic patterns use the same per-pixel value, calculated as
    // if the entire matrix were lit. No fading or peak history.
    PixelScale prepareTest(Rgb color, MatrixSize size, uint8_t requested) {
        if (!budget) return channelScale(requested);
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
        if (!budget) return channelScale(requested);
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

    void renderWash(Frame& frame, MatrixSize size, uint8_t requested, const Scene& scene, uint64_t nowMs) {
        auto palette = gradientPalette(scene.color);
        // Keep one gain for the whole loop. The per-channel maxima bound all
        // blends, including frames where different rows show different stops.
        Rgb bound{};
        for (const auto p : palette.stops) {
            bound = {std::max(bound.r, p.r), std::max(bound.g, p.g), std::max(bound.b, p.b)};
        }
        const unsigned count = sideLength(size) * sideLength(size);
        std::fill_n(frame.begin(), count, bound);
        peak = 0;
        const auto scale = prepare(frame, size, requested);
        const auto same = [](Rgb a, Rgb b) { return a.r == b.r && a.g == b.g && a.b == b.b; };
        // At low power multiple stops can round to the same value. Skip them
        // so the display doesn't freeze for whole sections of the cycle.
        unsigned n = 0;
        for (unsigned i = 0; i < palette.count; ++i) {
            const auto raw = palette.stops[i];
            auto color = scale.apply(raw);
            const auto high = std::max({raw.r, raw.g, raw.b});
            const auto low = std::min({raw.r, raw.g, raw.b});
            if (color.r == color.g && color.g == color.b && high > low) {
                if (color.r) {
                    // A tinted highlight rounded to grey. Keep the weakest
                    // channel below the others instead of flashing white.
                    if (raw.r == low) --color.r;
                    if (raw.g == low) --color.g;
                    if (raw.b == low) --color.b;
                } else {
                    // A dark stop can round to black. Retain one step only
                    // on channels already covered by the same budget bound.
                    const auto cap = scale.apply(bound);
                    if (raw.r == high && cap.r) color.r = 1;
                    if (raw.g == high && cap.g) color.g = 1;
                    if (raw.b == high && cap.b) color.b = 1;
                }
            }
            if (!n || !same(color, palette.stops[n - 1])) palette.stops[n++] = color;
        }
        if (n > 1 && same(palette.stops[0], palette.stops[n - 1])) --n;
        palette.count = n;
        // A very dim primary may have only one whole code left. Preserve
        // the fractional part of its peak without ever blinking pixels off.
        const auto first = palette.stops[0];
        if (n == 1 && first.r + first.g + first.b == 1 && budget >= 2 * count && maximumGain >= 512) {
            const unsigned channel = first.r ? bound.r : first.g ? bound.g : bound.b;
            const unsigned target = channel * scale.gain;
            if (target > kScaleUnit && target < 2 * kScaleUnit) {
                palette.count = 2;
                palette.stops[1] = {uint8_t(2 * first.r), uint8_t(2 * first.g), uint8_t(2 * first.b)};
                palette.blendLimit = (target - kScaleUnit) * 65536 / kScaleUnit;
            }
        }
        const auto order = size == MatrixSize::Side8 ? transitionOrder8.data() : transitionOrder16.data();
        renderGradient(frame, size, scene, nowMs, palette, order);
    }

    void renderPulse(Frame& frame, MatrixSize size, uint8_t requested, PulseSample pulse) {
        const unsigned count = sideLength(size) * sideLength(size);
        // Limit the full wash first. Recomputing gain on a fading frame would
        // brighten it again. Each output channel stays at or below this peak.
        std::fill_n(frame.begin(), count, pulse.peak);
        peak = 0;
        const auto top = prepare(frame, size, requested).apply(pulse.peak);
        const unsigned maximum = std::max({top.r, top.g, top.b});
        if (!maximum || !pulse.intensity) {
            std::fill_n(frame.begin(), count, Rgb{});
            return;
        }
        // Interpolate between adjacent intensity steps, never independent
        // RGB channels. Each pixel only dims on the way down.
        const unsigned target = maximum * pulse.intensity;
        const unsigned low = target >> 16;
        const unsigned extra = ((target & 65535) * count + 32768) >> 16;
        // Use the original channel ratios even while the brightness limiter
        // is ramping up. Ratios taken from the rounded peak can jump around.
        const auto base = pulse.peak;
        const unsigned strongest = std::max({base.r, base.g, base.b});
        const auto colorAt = [&](unsigned value) {
            const auto channel = [&](unsigned c, unsigned cap) {
                return static_cast<uint8_t>(std::min(cap, (c * value + strongest / 2) / strongest));
            };
            return Rgb{channel(base.r, top.r), channel(base.g, top.g), channel(base.b, top.b)};
        };
        const auto dim = colorAt(low);
        const auto bright = extra ? colorAt(low + 1) : dim;
        const auto order = size == MatrixSize::Side8 ? transitionOrder8.data() : transitionOrder16.data();
        for (unsigned i = 0; i < count; ++i) frame[i] = order[i] < extra ? bright : dim;
    }

private:
    // v11: ramp the capped slider value, independent of the number of lit LEDs.
    // A gain of level * 256 rounds each channel as (channel * level + 127) / 255.
    PixelScale channelScale(uint8_t requested) {
        constexpr unsigned step = 4;
        const unsigned target = std::min<unsigned>(requested, maximumGain / 256);
        if (target > level) level += std::min(step, target - level);
        else level -= std::min(step, level - target);
        return {level * 256};
    }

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
    unsigned level;
};

}  // namespace lamp
