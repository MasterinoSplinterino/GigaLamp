#include "brightness.h"

#include <cassert>
#include <cstdio>

namespace {

using namespace lamp;
constexpr unsigned kBudgetMa = 200;
constexpr unsigned kLimit = 128;

unsigned output(const Frame& frame, MatrixSize size, PixelScale scale) {
    unsigned total = 0;
    for (unsigned i = 0; i < sideLength(size) * sideLength(size); ++i) {
        const auto p = scale.apply(frame[i], i);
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
        assert(a > previousDense && b > previousSparse);
        previousDense = a;
        previousSparse = b;
    }
    assert(previousSparse == kLimit);
    assert(previousDense * kChannelMa >= (kBudgetMa - 1) * 255);

    // Even the first all-white frame after a small, bright highlight is limited.
    assert(output(white, size, sparse.prepare(white, size, 255)) == previousDense);
    Frame black{};
    assert(output(black, size, sparse.prepare(black, size, 0)) == 0);

    // Boot into a saved maximum, then fade down with no overshoot.
    BrightnessLimiter boot(kLimit, kBudgetMa);
    unsigned previous = 0;
    for (unsigned i = 0; i < 32; ++i) {
        const auto now = output(white, size, boot.prepare(white, size, 255));
        assert(now > previous && now - previous <= 84);
        previous = now;
    }
    assert(previous == previousDense);
    for (unsigned i = 0; i < 32; ++i) {
        const auto now = output(white, size, boot.prepare(white, size, 1));
        assert(now < previous);
        previous = now;
    }
    assert(previous > 0);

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
                const auto p = scale.apply(frame[i], i);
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
                const auto ref = scale.apply(rgb, 0);
                if (level && (rgb.r || rgb.g || rgb.b)) assert(ref.r || ref.g || ref.b);
                if (color == uint32_t(ColorTheme::Red)) assert(ref.r && !ref.g && !ref.b);
                if (color == uint32_t(ColorTheme::Blue)) assert(!ref.r && !ref.g && ref.b);
                if (color == uint32_t(ColorTheme::Emerald)) assert(!ref.r && ref.g && !ref.b);
                for (unsigned ms = 0; ms <= 6400; ms += 50) {
                    renderScene({effect, 0, 0, 0, color}, ms, size, frame);
                    for (unsigned i = 0; i < side * side; ++i) {
                        const bool on = effect == Effect::Solid || i % side == (ms % 3200) * side / 3200;
                        const auto expected = on ? ref : Rgb{};
                        const auto p = scale.apply(frame[i], i);
                        assert(p.r == expected.r && p.g == expected.g && p.b == expected.b);
                    }
                    output(frame, size, scale);
                }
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
        checkSteps(size);
        checkLowLight(size);
        checkColorTests(size);
        checkScenes(size);
    }
}
