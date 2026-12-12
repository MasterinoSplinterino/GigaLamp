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
        checkScenes(size);
    }
}
