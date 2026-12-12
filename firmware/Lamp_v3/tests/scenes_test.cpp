#include "scenes.h"

#include <algorithm>
#include <cassert>

namespace {

bool samePixel(lamp::Rgb a, lamp::Rgb b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

bool sameFrame(const lamp::Frame& a, const lamp::Frame& b) {
    return std::equal(a.begin(), a.end(), b.begin(), samePixel);
}

unsigned sum(lamp::Frame const& frame, uint8_t lamp::Rgb::* channel) {
    unsigned total = 0;
    for (auto pixel : frame) total += pixel.*channel;
    return total;
}

void checkFireTimer(lamp::MatrixSize size) {
    constexpr lamp::Scene timer{lamp::Effect::FireTimer, 5'000, 300'000, 1723};
    lamp::Frame frame{};
    lamp::Frame reference{};

    lamp::renderScene(timer, timer.startMs + 255'000, size, frame);
    assert(sum(frame, &lamp::Rgb::b) > sum(frame, &lamp::Rgb::r));

    // At 30s remaining, fire is red (no yellow phase) and flares brighter toward 0s.
    auto paletteAt = [&](uint32_t remaining, lamp::Frame& dest) {
        lamp::Scene sample = timer;
        sample.durationMs = 1000 + remaining;
        lamp::renderScene(sample, sample.startMs + 1000, size, dest);
    };
    auto totalLight = [](const lamp::Frame& f) {
        return sum(f, &lamp::Rgb::r) + sum(f, &lamp::Rgb::g) + sum(f, &lamp::Rgb::b);
    };
    paletteAt(45'000, reference);  // Calm blue
    paletteAt(30'000, frame);      // Red at 30s
    assert(sum(frame, &lamp::Rgb::r) > sum(frame, &lamp::Rgb::b) * 4);
    assert(sum(frame, &lamp::Rgb::r) > sum(frame, &lamp::Rgb::g) * 2);
    lamp::Frame fierce{};
    paletteAt(5'000, fierce);      // Blazing red near 0s
    assert(sum(fierce, &lamp::Rgb::r) > sum(fierce, &lamp::Rgb::b) * 3);
    assert(totalLight(fierce) > totalLight(reference));

    // Smooth color & flare ramp from blue (39s) through violet (34s) to red (30s) across the flame body.
    const unsigned bodyPixels = (size == lamp::MatrixSize::Side16 ? 11 : 6) * lamp::sideLength(size);
    for (uint32_t remaining = 39'000; remaining > 30'000; remaining -= 33) {
        paletteAt(remaining, frame);
        paletteAt(remaining - 33, reference);
        for (size_t i = 0; i < bodyPixels; ++i) {
            for (auto channel : {&lamp::Rgb::r, &lamp::Rgb::g, &lamp::Rgb::b}) {
                assert(std::abs(frame[i].*channel - reference[i].*channel) <= 5);
            }
        }
    }

    auto deadline = timer.startMs + timer.durationMs;
    lamp::renderScene(timer, deadline - 1, size, frame);
    lamp::renderScene({lamp::Effect::Siren, deadline}, deadline, size, reference);
    assert(!sameFrame(frame, reference));
    lamp::renderScene(timer, deadline, size, frame);
    assert(sameFrame(frame, reference));
    lamp::renderScene(timer, deadline + 910, size, frame);
    lamp::renderScene({lamp::Effect::Siren, deadline}, deadline + 910, size, reference);
    assert(sameFrame(frame, reference));

    // A renderer joining midway gets the same frame without replaying earlier frames.
    lamp::renderScene(timer, timer.startMs + 720, size, frame);
    lamp::renderScene(timer, timer.startMs + 50, size, reference);
    lamp::renderScene(timer, timer.startMs + 720, size, reference);
    assert(sameFrame(frame, reference));

    // Verify flame tongues and rising sparks in the top zone.
    const auto side = lamp::sideLength(size);
    const unsigned sparkStart = side == lamp::kMaxSide ? 11 : 6;
    auto brightness = [](lamp::Rgb p) -> unsigned { return p.r + p.g + p.b; };
    unsigned bottomEnergy = 0;
    unsigned topEnergy = 0;
    unsigned risingSparks = 0;
    for (uint64_t t = 0; t < 4'000; t += 65) {
        lamp::renderScene(timer, timer.startMs + t, size, frame);
        lamp::renderScene(timer, timer.startMs + t + 65, size, reference);
        for (unsigned x = 0; x < side; ++x) {
            bottomEnergy += brightness(frame[x]);
            topEnergy += brightness(frame[(side - 1) * side + x]);
            if (brightness(frame[sparkStart * side + x]) > 0
                && brightness(reference[(sparkStart + 1) * side + x]) > 0) {
                ++risingSparks;
            }
        }
    }
    assert(bottomEnergy > topEnergy * 6);
    assert(risingSparks > 0);
}

void checkSirenAndModeSwitch(lamp::MatrixSize size) {
    constexpr lamp::Scene siren{lamp::Effect::Siren, 0};
    lamp::Frame frame{};
    const auto side = lamp::sideLength(size);
    const auto end = frame.begin() + side * side;
    constexpr lamp::Rgb marker{1, 2, 3};
    frame.fill(marker);

    const auto energy = [](lamp::Rgb pixel) { return pixel.r + pixel.b; };
    lamp::renderScene(siren, 1'200 - 1'200 / (2 * side), size, frame);
    assert(energy(frame[side - 1]) > energy(frame[side - 2]));
    assert(energy(frame[0]) > energy(frame[1]));
    lamp::renderScene(siren, 0, size, frame);
    assert(frame[0].r == 255 && frame[0].g == 0 && frame[0].b == 0);
    assert(frame[side / 2].r == 0 && frame[side / 2].g == 0 && frame[side / 2].b == 255);
    // The beams sweep around the axis instead of swapping colours in place.
    lamp::renderScene(siren, 300, size, frame);
    assert(frame[side / 4].r == 255 && frame[side / 4].b == 0);
    assert(frame[3 * side / 4].b == 255 && frame[3 * side / 4].r == 0);
    assert(frame[0].r < 255 && frame[0].b < 255);
    lamp::renderScene(siren, 600, size, frame);
    assert(frame[side / 2].r == 255 && frame[0].b == 255);
    lamp::renderScene({lamp::Effect::Off, 1'401}, 1'401, size, frame);
    assert(std::all_of(frame.begin(), end, [](lamp::Rgb p) { return samePixel(p, {}); }));

    lamp::renderScene({lamp::Effect::Gradient, 0}, 0, size, frame);
    assert(!samePixel(frame[0], frame[side]));
    lamp::renderScene({lamp::Effect::ColorCycle, 0}, 0, size, frame);
    assert(std::all_of(frame.begin(), end, [&](lamp::Rgb p) { return samePixel(p, frame[0]); }));
    assert(std::all_of(end, frame.end(), [&](lamp::Rgb p) { return samePixel(p, marker); }));
}

void checkSparklerAndCountdown(lamp::MatrixSize size) {
    const auto side = lamp::sideLength(size);
    const lamp::Scene sparkler{lamp::Effect::Sparkler, 0, lamp::kDefaultTimerMs, 0};
    lamp::Frame frame{}, reference{};
    lamp::renderScene(sparkler, 0, size, frame);
    assert(frame[(side - 1) * side].r > 200 && frame[(side - 1) * side].b < 200);
    for (const uint32_t elapsed : {1'000u, 1'500u}) {
        lamp::renderScene(sparkler, elapsed, size, frame);
        const unsigned y = side - 1 - elapsed * side / 2'000;
        assert(frame[y * side].r > 130);
    }
    lamp::renderScene(sparkler, 0, size, frame);
    lamp::renderScene(sparkler, 8'000, size, reference);
    assert(sameFrame(frame, reference));

    const lamp::Scene countdown{lamp::Effect::Countdown, 1'000, lamp::kCountdownMs, 1723};
    lamp::Effect decoded{};
    assert(lamp::parseEffect("sparkler", decoded) && decoded == lamp::Effect::Sparkler);
    assert(lamp::parseEffect("countdown", decoded) && decoded == lamp::Effect::Countdown);
    lamp::Playback playback{countdown};
    assert(playback.remainingMs(1'000) == 20'000);
    assert(playback.remainingMs(11'000) == 10'000);
    assert(playback.visibleScene(20'999).effect == lamp::Effect::Countdown);
    assert(playback.remainingMs(21'000) == 0);
    assert(playback.visibleScene(21'000).effect == lamp::Effect::Interlude);

    const auto topRow = frame.begin() + (side - 1) * side;
    const auto end = frame.begin() + side * side;
    const uint32_t rowMs = lamp::kCountdownMs / side;
    const auto dark = [](lamp::Rgb pixel) { return samePixel(pixel, {}); };
    lamp::renderScene(countdown, countdown.startMs, size, frame);
    assert(std::all_of(frame.begin(), end, dark));
    lamp::renderScene(countdown, countdown.startMs + rowMs / 2, size, frame);
    assert(std::all_of(frame.begin(), topRow, dark));
    assert(std::all_of(topRow, end, [](lamp::Rgb pixel) { return pixel.r > 0 && pixel.r < 160; }));

    // At each row boundary the lower rows are still dark, including the sparks.
    for (unsigned rows = 1; rows < side; ++rows) {
        lamp::renderScene(countdown, countdown.startMs + rowMs * rows, size, frame);
        const auto unlit = frame.begin() + (side - rows) * side;
        assert(std::all_of(frame.begin(), unlit, dark));
    }

    lamp::renderScene(countdown, countdown.startMs + 19'000, size, frame);
    const unsigned sparkRow = (side / 2 - 1) * side;
    assert(frame[sparkRow].b > 15 && frame[sparkRow + side - 1].b > 15);

    // Sparks start reaching the lowest row near the deadline.
    std::array<bool, 2> lowerHalves{};
    const uint64_t deadline = countdown.startMs + lamp::kCountdownMs;
    for (uint64_t t = deadline - rowMs; t < deadline; t += 33) {
        lamp::renderScene(countdown, t, size, frame);
        assert(sum(frame, &lamp::Rgb::r) > sum(frame, &lamp::Rgb::b));
        assert(std::all_of(topRow, end, [](lamp::Rgb pixel) { return pixel.r >= 100; }));
        for (unsigned x = 0; x < side; ++x) {
            if (frame[x].r >= 20) lowerHalves[x >= side / 2] = true;
        }
    }
    assert(lowerHalves[0] && lowerHalves[1]);
    lamp::renderScene(countdown, 10'500, size, frame);
    lamp::renderScene(countdown, 10'550, size, reference);
    assert(!sameFrame(frame, reference));
    lamp::renderScene(countdown, 10'500, size, reference);
    assert(sameFrame(frame, reference));

    for (const uint32_t t : {21'000u, 21'780u, 21'780u + lamp::kRoundMs}) {
        lamp::renderScene(countdown, t, size, frame);
        lamp::renderScene(playback.visibleScene(t), t, size, reference);
        assert(sameFrame(frame, reference));
    }
}

void checkMatrixLayouts(lamp::MatrixSize size) {
    constexpr lamp::MatrixLayout defaultLayout{true, false, false, false};
    const auto side = lamp::sideLength(size);
    assert(defaultLayout.ledIndex(0, 0, size) == 0);
    assert(defaultLayout.ledIndex(0, 1, size) == 2 * side - 1);
    assert(defaultLayout.ledIndex(side - 1, 1, size) == side);

    for (unsigned flags = 0; flags < 16; ++flags) {
        lamp::MatrixLayout layout{bool(flags & 1), bool(flags & 2), bool(flags & 4), bool(flags & 8)};
        std::array<bool, lamp::kMaxPixelCount> used{};
        for (std::size_t y = 0; y < side; ++y) {
            for (std::size_t x = 0; x < side; ++x) {
                auto index = layout.ledIndex(x, y, size);
                assert(index < side * side && !used[index]);
                used[index] = true;
            }
        }
    }
}

void checkInterludeAndPerlin(lamp::MatrixSize size) {
    using lamp::Effect;
    lamp::Playback playback{{Effect::FireTimer, 1'000, 10'000}};
    // Interlude replaces the current scene and keeps looping instead of ending after one pass.
    playback.start({Effect::Interlude, 2'000});
    assert(playback.visibleScene(2'120).effect == Effect::Interlude);
    assert(playback.visibleScene(60'000).effect == Effect::Interlude);
    assert(playback.remainingMs(2'120) == 0);
    playback.start({Effect::Perlin, 11'300, lamp::kDefaultTimerMs, 1723});
    assert(playback.visibleScene(11'301).effect == Effect::Perlin);
    assert(playback.remainingMs(11'301) == 0);

    lamp::Frame frame{};
    lamp::Frame reference{};
    const auto count = lamp::sideLength(size) * lamp::sideLength(size);
    for (unsigned slot = 0; slot < lamp::kHallSize; ++slot) {
        const unsigned seed = 0x134ac290u + slot;
        const auto color = lamp::customColor(255, 0, 0);
        const lamp::Scene countdown{Effect::Countdown, 1000, lamp::kCountdownMs, 1723, color, seed};
        const lamp::Scene interlude{Effect::Interlude, 21000, lamp::kDefaultTimerMs, seed, color};
        bool lit = false;
        for (unsigned t = 21000; t < 21000 + lamp::kRoundMs * 3; t += 33) {
            lamp::renderScene(interlude, t, size, frame);
            lamp::renderScene(countdown, t, size, reference);
            assert(sameFrame(frame, reference));
            assert(!frame[0].g && !frame[0].b);
            lit |= frame[0].r == 255;
            assert(std::all_of(frame.begin(), frame.begin() + count, [&](auto p){ return samePixel(p, frame[0]); }));
        }
        assert(lit);
    }
    lamp::renderScene(playback.base, 11'300, size, frame);
    lamp::renderScene(playback.base, 12'300, size, reference);
    assert(!sameFrame(frame, reference));
}

}  // namespace

int main() {
    for (auto size : {lamp::MatrixSize::Side8, lamp::MatrixSize::Side16}) {
        checkFireTimer(size);
        checkSparklerAndCountdown(size);
        checkSirenAndModeSwitch(size);
        checkMatrixLayouts(size);
        checkInterludeAndPerlin(size);
        for (auto effect : {lamp::Effect::Comets, lamp::Effect::Rain, lamp::Effect::Helix,
                            lamp::Effect::Confetti, lamp::Effect::Particles, lamp::Effect::Vortex, lamp::Effect::Lava,
                            lamp::Effect::Sparkler}) {
            lamp::Effect decoded{};
            assert(lamp::parseEffect(lamp::effectName(effect), decoded) && decoded == effect);
            lamp::Frame a{}, b{};
            lamp::renderScene({effect, 0, lamp::kDefaultTimerMs, 1723}, 123, size, a);
            lamp::renderScene({effect, 0, lamp::kDefaultTimerMs, 1723}, 623, size, b);
            unsigned changed = 0;
            const auto count = lamp::sideLength(size) * lamp::sideLength(size);
            for (unsigned i = 0; i < count; ++i) {
                const int delta = std::abs(a[i].r - b[i].r) + std::abs(a[i].g - b[i].g) + std::abs(a[i].b - b[i].b);
                if (delta > 32) ++changed;
            }
            assert(changed >= count / 10);
        }

        // Verify palette parsing, formatting, and recoloring (e.g. brand blue vs red & custom RGB).
        uint32_t blue = 0, red = 0, custom = 0;
        assert(lamp::parseColor("blue", blue) && blue == lamp::kDefaultColor);
        assert(lamp::parseColor("red", red));
        assert(lamp::parseColor("#12ab34", custom));
        char formatted[16]{};
        lamp::formatColor(custom, formatted);
        assert(std::string_view(formatted) == "#12ab34");
        lamp::Frame fBlue{}, fRed{};
        for (auto eff : {lamp::Effect::Confetti, lamp::Effect::Comets, lamp::Effect::Gradient}) {
            lamp::renderScene({eff, 0, lamp::kDefaultTimerMs, 1723, blue}, 500, size, fBlue);
            lamp::renderScene({eff, 0, lamp::kDefaultTimerMs, 1723, red}, 500, size, fRed);
            assert(sum(fBlue, &lamp::Rgb::b) > sum(fBlue, &lamp::Rgb::r) * 2);
            assert(sum(fRed, &lamp::Rgb::r) > sum(fRed, &lamp::Rgb::b) * 2);
        }
        // Verify Pulse: smooth fade-in (1.5s), solid 3s hold, smooth fade-out (1.5s), uniform single color.
        lamp::Scene pulse{lamp::Effect::Pulse, 0, lamp::kDefaultTimerMs, 1723, blue};
        lamp::Frame pStart{}, pMid{}, pHoldA{}, pHoldB{}, pOut{}, pDark{};
        lamp::renderScene(pulse, 0, size, pStart);
        lamp::renderScene(pulse, 750, size, pMid);
        lamp::renderScene(pulse, 1500, size, pHoldA);
        lamp::renderScene(pulse, 4499, size, pHoldB);
        lamp::renderScene(pulse, 5250, size, pOut);
        lamp::renderScene(pulse, 6200, size, pDark);
        const auto count = lamp::sideLength(size) * lamp::sideLength(size);
        assert(sum(pStart, &lamp::Rgb::b) == 0 && sum(pDark, &lamp::Rgb::b) == 0);
        assert(sameFrame(pHoldA, pHoldB));
        assert(std::all_of(pHoldA.begin(), pHoldA.begin() + count, [&](lamp::Rgb p) { return samePixel(p, pHoldA[0]); }));
        assert(pHoldA[0].b > pMid[0].b && pMid[0].b > 0);
        assert(pHoldA[0].b > pOut[0].b && pOut[0].b > 0);

        // Every non-fire continuous animation must loop seamlessly (exact period divisible by 50ms).
        for (auto effect : {lamp::Effect::Siren, lamp::Effect::Gradient, lamp::Effect::ColorCycle,
                            lamp::Effect::Perlin, lamp::Effect::Comets, lamp::Effect::Rain,
                            lamp::Effect::Helix, lamp::Effect::Confetti, lamp::Effect::Particles,
                            lamp::Effect::Vortex, lamp::Effect::Lava, lamp::Effect::Pulse,
                            lamp::Effect::Sparkler}) {
            const uint32_t period = lamp::loopDurationMs(effect);
            assert(period > 0 && period % 50 == 0);
            lamp::Scene s{effect, 0, lamp::kDefaultTimerMs, 1723, blue};
            lamp::Frame f0{}, fPeriod{}, fMid0{}, fMidPeriod{};
            lamp::renderScene(s, 0, size, f0);
            lamp::renderScene(s, period, size, fPeriod);
            lamp::renderScene(s, 350, size, fMid0);
            lamp::renderScene(s, period + 350, size, fMidPeriod);
            assert(sameFrame(f0, fPeriod));
            assert(sameFrame(fMid0, fMidPeriod));
        }
    }
}
