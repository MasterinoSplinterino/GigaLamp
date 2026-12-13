#include "brightness.h"
#include "wifi_alert.h"

#include <cassert>
#include <cstdio>

namespace {

using namespace lamp;
constexpr unsigned kBudgetMa = 200;
constexpr unsigned kLimit = 128;

void checkV11Scale(MatrixSize size) {
    Frame white, one{};
    white.fill({255, 255, 255});
    one[0] = {255, 0, 0};
    BrightnessLimiter dense(kLimit, 0), sparse(kLimit, 0), pattern(kLimit, 0);
    auto verify = [&](unsigned target, unsigned expected) {
        const auto scale = dense.prepare(white, size, target);
        assert(scale.gain == sparse.prepare(one, size, target).gain);
        assert(scale.gain == pattern.prepareTest(white[0], size, target).gain);
        for (unsigned c = 0; c <= 255; ++c) {
            const auto v = static_cast<uint8_t>(c);
            const auto p = scale.apply({v, v, v});
            assert(p.r == (c * expected + 127) / 255 && p.g == p.r && p.b == p.r);
        }
    };
    // v11 starts at 64 and moves by at most four codes per frame.
    for (unsigned n = 1; n <= 16; ++n) verify(255, 64 + 4 * n);
    for (unsigned n = 1; n <= 32; ++n) verify(1, std::max(1u, 128 - 4 * n));
    for (unsigned n = 1; n <= 255; ++n) verify(n, std::min(n, kLimit));

    Frame frame{};
    BrightnessLimiter smooth(kLimit, 0);
    for (unsigned i = 0; i < 16; ++i) smooth.renderPulse(frame, size, 230, {{255, 0, 0}, 65536});
    assert(frame[0].r == 128);
    smooth.renderPulse(frame, size, 230, {{255, 0, 0}, 0});
    assert(frame[0].r == 0);
    for (auto effect : {Effect::Gradient, Effect::ColorCycle}) {
        const Scene scene{effect, 0};
        for (unsigned t = 0; t < 8000; t += 33) {
            smooth.renderWash(frame, size, 230, scene, t);
            for (unsigned i = 0; i < sideLength(size) * sideLength(size); ++i) {
                const auto p = frame[i];
                assert(std::max({p.r, p.g, p.b}) <= kLimit);
            }
        }
    }
}

unsigned output(const Frame& frame, MatrixSize size, PixelScale scale) {
    unsigned total = 0;
    for (unsigned i = 0; i < sideLength(size) * sideLength(size); ++i) {
        const auto p = scale.apply(frame[i]);
        assert(p.r <= kLimit && p.g <= kLimit && p.b <= kLimit);
        assert(p.r <= frame[i].r && p.g <= frame[i].g && p.b <= frame[i].b);
        total += p.r + p.g + p.b;
    }
    assert(total * kChannelMa <= kBudgetMa * 255);
    return total;
}

void checkSteps(MatrixSize size) {
    Frame white;
    white.fill({255, 255, 255});
    Frame single{};
    single[0] = {255, 0, 0};
    BrightnessLimiter dense(kLimit, kBudgetMa), sparse(kLimit, kBudgetMa);
    unsigned previousDense = 0, previousSparse = 0;
    for (unsigned percent = 1; percent <= 100; ++percent) {
        const unsigned target = (percent * 255 + 50) / 100;
        const auto a = output(white, size, dense.prepare(white, size, target));
        const auto b = output(single, size, sparse.prepare(single, size, target));
        // Full white advances only in whole-matrix steps under the USB budget.
        assert(a >= previousDense && a > 0 && b > previousSparse);
        assert(a % (3 * sideLength(size) * sideLength(size)) == 0);
        previousDense = a;
        previousSparse = b;
    }
    assert(previousSparse == kLimit);
    const unsigned whiteStep = 3 * sideLength(size) * sideLength(size);
    assert((previousDense + whiteStep) * kChannelMa > kBudgetMa * 255);

    // Even the first all-white frame after a small, bright highlight is limited.
    assert(output(white, size, sparse.prepare(white, size, 255)) == previousDense);
    Frame black{};
    assert(output(black, size, sparse.prepare(black, size, 0)) == 0);

    // Boot into a saved maximum, then fade down with no overshoot.
    BrightnessLimiter boot(kLimit, kBudgetMa);
    unsigned previous = 0;
    for (unsigned i = 0; i < 32; ++i) {
        const auto now = output(white, size, boot.prepare(white, size, 255));
        assert(now >= previous && now - previous <= whiteStep);
        previous = now;
    }
    assert(previous == previousDense);
    for (unsigned i = 0; i < 32; ++i) {
        const auto now = output(white, size, boot.prepare(white, size, 1));
        assert(now <= previous);
        previous = now;
    }
    assert(previous == whiteStep && previous < previousDense);

    if (size == MatrixSize::Side8) {
        for (unsigned i = 64; i < single.size(); ++i) single[i] = {255, 255, 255};
        BrightnessLimiter small(kLimit, kBudgetMa);
        for (unsigned i = 0; i < 32; ++i) small.prepare(single, size, 255);
        assert(output(single, size, small.prepare(single, size, 255)) == kLimit);
    }
}

void checkLowLight(MatrixSize size) {
    const unsigned count = sideLength(size) * sideLength(size);
    for (unsigned percent : {5, 10, 15, 21, 25}) {
        Frame frame{}, previous{};
        BrightnessLimiter limiter(kLimit, kBudgetMa);
        unsigned changes = 0;
        const Scene scene{Effect::ColorCycle, 0, 0, 1723, static_cast<uint32_t>(ColorTheme::Gold)};
        for (unsigned t = 0; t < 300; ++t) {
            renderScene(scene, t * 1000 / 30, size, frame);
            const auto scale = limiter.prepare(frame, size, (percent * 255 + 50) / 100);
            output(frame, size, scale);
            for (unsigned i = 0; i < count; ++i) {
                const auto p = scale.apply(frame[i]);
                // Gold must not turn a single LED pure green or blue.
                assert(p.r >= p.g && p.g >= p.b);
                const auto last = previous[i];
                if (t >= 30 && (last.r != p.r || last.g != p.g || last.b != p.b)) ++changes;
                previous[i] = p;
            }
        }
        // At 30 fps a slowly evolving wash should leave most LEDs steady.
        assert(changes * 10 < 270 * count);
    }
}

void checkBlue(MatrixSize size) {
    const unsigned count = sideLength(size) * sideLength(size);
    const auto blue = testColor(uint32_t(ColorTheme::Blue));
    BrightnessLimiter fill(kLimit, kBudgetMa);
    auto step = [&](unsigned percent) {
        return fill.prepareTest(blue, size, (percent * 255 + 50) / 100).apply(blue).b;
    };
    assert(step(0) == 0 && step(5) < step(13) && step(13) < step(25));
    unsigned previous = 0;
    for (unsigned percent = 1; percent <= 100; ++percent) {
        const unsigned b = step(percent);
        assert(b >= previous && b * count * kChannelMa <= kBudgetMa * 255);
        previous = b;
    }
    assert((previous + 1) * count * kChannelMa > kBudgetMa * 255);
    for (auto effect : {Effect::ColorCycle, Effect::Gradient, Effect::Perlin, Effect::Vortex}) {
        for (unsigned percent : {5, 10, 13, 21, 25, 50, 100}) {
            BrightnessLimiter limiter(kLimit, kBudgetMa);
            Frame frame{};
            Rgb last{};
            bool changed = false;
            for (unsigned t = 0; t < 480; ++t) {
                renderScene({effect, 0, 0, 1723, uint32_t(ColorTheme::Blue)}, t * 1000 / 30, size, frame);
                const auto scale = limiter.prepare(frame, size, (percent * 255 + 50) / 100);
                output(frame, size, scale);
                const auto first = scale.apply(frame[0]);
                for (unsigned i = 0; i < count; ++i) {
                    const auto p = scale.apply(frame[i]);
                    assert(p.r == 0 && (p.b ? p.b > p.g : !p.g));
                    if (effect == Effect::ColorCycle) {
                        assert(p.b && p.g == first.g && p.b == first.b);
                    }
                }
                if (t > 240 && (first.b != last.b || first.g != last.g)) changed = true;
                last = first;
            }
            if (effect == Effect::ColorCycle && percent >= 10) assert(changed);
        }
    }
}

void checkDarkGaps(MatrixSize size) {
    const unsigned side = sideLength(size);
    for (auto color : {kDefaultColor, uint32_t(ColorTheme::Rainbow), customColor(150, 45, 80)}) {
        for (auto effect : {Effect::Vortex, Effect::Helix}) {
            BrightnessLimiter limiter(kLimit, kBudgetMa);
            Frame frame{};
            // Start with a lit frame to catch pixels left behind on a mode switch.
            frame.fill({255, 255, 255});
            bool wasOff[kMaxPixelCount]{};
            bool wasOn[kMaxPixelCount]{};
            for (unsigned ms = 0; ms < loopDurationMs(effect); ms += 33) {
                renderScene({effect, 0, 0, 1723, color}, ms, size, frame);
                const auto scale = limiter.prepare(frame, size, 255);
                output(frame, size, scale);
                for (unsigned y = 0; y < side; ++y) {
                    unsigned dark = 0;
                    for (unsigned x = 0; x < side; ++x) {
                        const unsigned i = y * side + x;
                        const auto raw = frame[i];
                        const auto p = scale.apply(raw);
                        if (!raw.r && !raw.g && !raw.b) {
                            assert(!p.r && !p.g && !p.b);
                            wasOff[i] = true;
                            ++dark;
                        }
                        if (p.r || p.g || p.b) wasOn[i] = true;
                    }
                    assert(dark >= side / 4 && dark < side);
                }
            }
            for (unsigned i = 0; i < side * side; ++i) assert(wasOff[i] && wasOn[i]);
        }
    }
}

void checkColorTests(MatrixSize size) {
    const unsigned side = sideLength(size);
    BrightnessLimiter limiter(kLimit, kBudgetMa);
    Frame frame{};
    for (const auto effect : {Effect::Solid, Effect::Stripe}) {
        Effect parsed{};
        assert(parseEffect(effectName(effect), parsed) && parsed == effect);
        for (auto color : {uint32_t(ColorTheme::Red), uint32_t(ColorTheme::Emerald), uint32_t(ColorTheme::Blue),
                           uint32_t(ColorTheme::Rainbow), customColor(211, 37, 3), customColor(0, 0, 0)}) {
            const auto rgb = testColor(color);
            for (unsigned level : {1, 13, 54, 255}) {
                const auto scale = limiter.prepareTest(rgb, size, level);
                const auto ref = scale.apply(rgb);
                if (level && (rgb.r || rgb.g || rgb.b)) assert(ref.r || ref.g || ref.b);
                if (color == uint32_t(ColorTheme::Red)) assert(ref.r && !ref.g && !ref.b);
                if (color == uint32_t(ColorTheme::Blue)) assert(!ref.r && !ref.g && ref.b);
                if (color == uint32_t(ColorTheme::Emerald)) assert(!ref.r && ref.g && !ref.b);
                for (unsigned ms = 0; ms <= 6400; ms += 50) {
                    renderScene({effect, 0, 0, 0, color}, ms, size, frame);
                    for (unsigned i = 0; i < side * side; ++i) {
                        const bool on = effect == Effect::Solid || i % side == (ms % 3200) * side / 3200;
                        const auto expected = on ? ref : Rgb{};
                        const auto p = scale.apply(frame[i]);
                        assert(p.r == expected.r && p.g == expected.g && p.b == expected.b);
                    }
                    output(frame, size, scale);
                }
            }
        }
    }
}

void checkWashes(MatrixSize size) {
    const unsigned count = sideLength(size) * sideLength(size);
    for (auto effect : {Effect::ColorCycle, Effect::Gradient}) {
        for (auto color : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, customColor(255,255,255), customColor(80,40,120)}) {
            for (unsigned power : {13, 33, 54, 153, 255}) {
                BrightnessLimiter limiter(kLimit, kBudgetMa);
                Frame frame{}, previous{};
                unsigned changes = 0;
                for (unsigned t = 0; t <= 480; ++t) {
                    const Scene scene{effect, 0, 0, 1723, color};
                    limiter.renderWash(frame, size, power, scene, t * 1000 / 30);
                    output(frame, size, PixelScale{kScaleUnit});
                    if (t > 240) {
                        unsigned changed = 0;
                        for (unsigned j = 0; j < count; ++j) {
                            const auto p = frame[j], old = previous[j];
                            if (color == kDefaultColor) assert(!p.r && p.b > p.g);
                            if (p.r != old.r || p.g != old.g || p.b != old.b) ++changed;
                            if (effect == Effect::ColorCycle) {
                                for (auto c : {&Rgb::r, &Rgb::g, &Rgb::b}) {
                                    const int delta = int(p.*c) - int(frame[0].*c);
                                    assert(delta >= -1 && delta <= 1);
                                }
                            }
                        }
                        if (changed) ++changes;
                        if (size == MatrixSize::Side16) assert(changed < count / 4);
                    }
                    previous = frame;
                }
                if (size == MatrixSize::Side16 && color == kDefaultColor)
                    assert(changes > (power == 13 ? 90u : 210u));
            }
        }
    }
}

void checkHall(MatrixSize size) {
    constexpr unsigned rounds = 100;
    for (auto color : {uint32_t(ColorTheme::Red), uint32_t(ColorTheme::Rainbow)}) {
        unsigned litSamples = 0, samples = 0;
        for (unsigned slot = 0; slot < kHallSize; ++slot) {
            BrightnessLimiter limiter(kLimit, kBudgetMa);
            const Scene scene{Effect::Interlude, 0, 0, 0x60321af0u + slot, color};
            Frame frame{};
            unsigned lastStart = 0, starts = 0, previous = 0;
            Rgb tint{};
            bool varied = false, fading = false;
            for (unsigned ms = 0; ms < rounds * kRoundMs; ms += 33) {
                const auto pulse = samplePulse(scene, ms);
                limiter.renderPulse(frame, size, 153, pulse);
                const auto sum = output(frame, size, PixelScale{kScaleUnit});
                if (pulse.intensity && !previous) {
                    if (starts) {
                        assert(ms - lastStart >= 2600);
                        varied |= tint.r != pulse.peak.r || tint.b != pulse.peak.b || tint.g != pulse.peak.g;
                    }
                    lastStart = ms;
                    ++starts;
                    tint = pulse.peak;
                    fading = false;
                }
                if (pulse.intensity) {
                    assert(tint.r == pulse.peak.r && tint.g == pulse.peak.g && tint.b == pulse.peak.b);
                    if (color == uint32_t(ColorTheme::Red)) assert(tint.r == 255 && !tint.g && !tint.b);
                    if (pulse.intensity < previous) fading = true;
                    if (fading) assert(pulse.intensity <= previous);
                } else if (previous) {
                    assert(ms - lastStart >= 1950 && ms - lastStart <= 2050);
                }
                previous = pulse.intensity;
                litSamples += sum > 0;
                ++samples;
            }
            assert(starts == rounds);
            assert(varied == (color == uint32_t(ColorTheme::Rainbow)));
        }
        const double mean = double(kHallSize) * litSamples / samples;
        assert(mean > 3.3 && mean < 3.7);
        std::printf("10 lamps, %u rounds, palette %u: %.2f lit on average\n", rounds, color, mean);
    }
}

void checkWifiAlert(MatrixSize size) {
    WifiAlert alarm;
    alarm.update(WifiLink::Standalone, 0);
    assert(!alarm.active(60000));
    alarm.update(WifiLink::Offline, 60000);
    assert(!alarm.active(74999) && alarm.active(75000));
    alarm.update(WifiLink::Connected, 75100);
    assert(!alarm.active(75100));
    alarm.update(WifiLink::Offline, 76000);
    alarm.update(WifiLink::Connected, 80999);
    assert(!alarm.active(81000));
    alarm.update(WifiLink::Offline, 82000);
    alarm.update(WifiLink::Offline, 85000);
    assert(!alarm.active(86999) && alarm.active(87000));
    const auto side = sideLength(size);
    BrightnessLimiter limiter(kLimit, kBudgetMa);
    Frame frame{};
    for (unsigned power : {1, 13, 54, 153, 255}) {
        unsigned red = 0;
        for (unsigned t : {0, 799, 800, 1399, 1400, 2400, 2800}) {
            const auto scale = alarm.render(frame, size, power, 87000 + t, limiter);
            output(frame, size, scale);
            if (!t) red = scale.apply(frame[0]).r;
            bool icon = false;
            for (unsigned i = 0; i < side * side; ++i) {
                const auto p = scale.apply(frame[i]);
                if (i < 2 * side) {
                    assert(p.r && p.r == red && !p.g && !p.b);
                } else if (p.r || p.g || p.b) {
                    assert(p.r >= p.g && p.g && !p.b);
                    icon = true;
                }
            }
            assert(icon == (t % 1400 < 800));
        }
    }
    alarm.update(WifiLink::Connected, 90000);
    assert(!alarm.active(90000));
}

void checkPulse(MatrixSize size) {
    const unsigned count = sideLength(size) * sideLength(size);
    for (auto color : {kDefaultColor, uint32_t(ColorTheme::Red), uint32_t(ColorTheme::Gold),
                       uint32_t(ColorTheme::Rainbow), customColor(255,255,255), customColor(32,55,77)}) {
        for (unsigned power : {1, 13, 33, 54, 153, 255}) {
            BrightnessLimiter limiter(kLimit, kBudgetMa);
            const Scene scene{Effect::Pulse, 123, 0, 0, color};
            Frame frame{}, previous{};
            unsigned top = 0, last = 0, changes = 0;
            for (unsigned i = 0; i < 198; ++i) {
                const auto t = i * 1000 / 30;
                const auto sample = samplePulse(scene, scene.startMs + t);
                limiter.renderPulse(frame, size, power, sample);
                const auto total = output(frame, size, PixelScale{kScaleUnit});
                for (unsigned j = 0; j < count; ++j) {
                    const auto p = frame[j], old = previous[j];
                    if (color == kDefaultColor) assert(!p.r && (p.b ? p.b > p.g : !p.g));
                    if (t <= 1500) assert(p.r >= old.r && p.g >= old.g && p.b >= old.b);
                    if (t >= 4500) assert(p.r <= old.r && p.g <= old.g && p.b <= old.b);
                    if (t >= 1500 && t <= 4500) {
                        assert(p.r == frame[0].r && p.g == frame[0].g && p.b == frame[0].b);
                    }
                }
                if (!t || t >= 6000) assert(total == 0);
                if (t == 1500) top = total;
                if (t >= 1500 && t <= 4500) assert(total && total == top);
                if (t > 4500 && t <= 6000) {
                    if (total != last) ++changes;
                    assert((last - total) * 10 <= top);
                }
                previous = frame;
                last = total;
            }
            assert(changes >= 36);
            if (size == MatrixSize::Side16 && color == kDefaultColor && power == 54) {
                assert(top == 3 * count && changes == 45);
            }
        }
    }
}

void checkScenes(MatrixSize size) {
    Frame frame{};
    BrightnessLimiter limiter(kLimit, kBudgetMa);
    unsigned frames = 0;
    for (auto effect : {Effect::Gradient, Effect::Perlin, Effect::Pulse, Effect::Interlude,
                        Effect::Countdown, Effect::FireTimer, Effect::Siren, Effect::ColorCycle,
                        Effect::Comets, Effect::Rain, Effect::Helix, Effect::Confetti, Effect::Particles,
                        Effect::Vortex, Effect::Lava, Effect::Sparkler, Effect::Off}) {
        for (auto color : {kDefaultColor, static_cast<uint32_t>(ColorTheme::Rainbow), customColor(255, 255, 255)}) {
            const Scene scene{effect, 0, kCountdownMs, 1723, color};
            for (unsigned t = 0; t <= kCountdownMs + 1000; t += 33) {
                renderScene(scene, t, size, frame);
                const auto total = output(frame, size, limiter.prepare(frame, size, 255));
                if (effect == Effect::Off) assert(total == 0);
                ++frames;
            }
        }
    }
    std::printf("%ux%u: %u scene frames within RGB budget\n", sideLength(size), sideLength(size), frames);
}

}  // namespace

int main() {
    for (auto size : {lamp::MatrixSize::Side8, lamp::MatrixSize::Side16}) {
        checkV11Scale(size);
        checkSteps(size);
        checkLowLight(size);
        checkBlue(size);
        checkDarkGaps(size);
        checkColorTests(size);
        checkPulse(size);
        checkWifiAlert(size);
        checkHall(size);
        checkWashes(size);
        checkScenes(size);
    }
}
