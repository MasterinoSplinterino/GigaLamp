#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lamp {

enum class MatrixSize : uint8_t {
    Side8 = 8,
    Side16 = 16,
};

constexpr unsigned sideLength(MatrixSize size) {
    return static_cast<unsigned>(size);
}

constexpr unsigned kMaxSide = sideLength(MatrixSize::Side16);
constexpr std::size_t kMaxPixelCount = kMaxSide * kMaxSide;
constexpr uint32_t kDefaultTimerMs = 300'000;

enum class ColorTheme : uint8_t {
    Blue = 0,
    Cyan,
    Violet,
    Sunset,
    Gold,
    Red,
    Emerald,
    Rainbow,
};

constexpr uint32_t kCustomColorFlag = 0x01000000u;
constexpr uint32_t kDefaultColor = static_cast<uint32_t>(ColorTheme::Blue);

constexpr uint32_t customColor(uint8_t r, uint8_t g, uint8_t b) {
    return kCustomColorFlag | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
}

bool parseColor(std::string_view value, uint32_t& color);
void formatColor(uint32_t color, char out[16]);

struct Rgb {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

// Logical frame in row-major order. Row zero is the bottom of the cylinder.
// Only the first sideLength(size)^2 pixels belong to the selected matrix.
using Frame = std::array<Rgb, kMaxPixelCount>;

enum class Effect {
    Off,
    FireTimer,
    Siren,
    Gradient,
    ColorCycle,
    Perlin,
    Interlude,
    Comets,
    Rain,
    Helix,
    Confetti,
    Particles,
    Vortex,
    Lava,
    Pulse,
    Sparkler,
    Countdown,
    Solid,
    Stripe,
};

constexpr bool isColorTest(Effect effect) {
    return effect == Effect::Solid || effect == Effect::Stripe;
}

Rgb testColor(uint32_t color);
const char* effectName(Effect effect);
bool parseEffect(std::string_view name, Effect& effect);
uint32_t loopDurationMs(Effect effect);

struct Scene {
    Effect effect;
    uint64_t startMs;
    uint32_t durationMs = kDefaultTimerMs;
    uint32_t seed = 0;
    uint32_t color = kDefaultColor;
    uint32_t interludeSeed = 0;  // After countdown. Keep the countdown itself in sync.
};

struct GradientPalette {
    std::array<Rgb, 8> stops;
    unsigned count;
    unsigned blendLimit = 65536;
};
GradientPalette gradientPalette(uint32_t color);
void renderGradient(Frame& frame, MatrixSize size, const Scene& scene, uint64_t nowMs,
                    const GradientPalette& palette, const uint8_t* order = nullptr);

struct PulseSample {
    Rgb peak;
    unsigned intensity;  // 0..65536
};
PulseSample samplePulse(const Scene& scene, uint64_t nowMs);

constexpr uint32_t kInterludeMs = 4'200;
constexpr unsigned kHallSize = 10;
constexpr unsigned kBeatMs = 560;
constexpr unsigned kRoundMs = kHallSize * kBeatMs;
constexpr uint32_t kCountdownMs = 20'000;

struct Playback {
    Scene base;
    Scene interlude{Effect::Off, 0};

    void start(Scene scene);
    uint32_t remainingMs(uint64_t nowMs) const;
    Scene visibleScene(uint64_t nowMs) const;
};

struct MatrixLayout {
    bool serpentine;
    bool columnMajor;
    bool flipX;
    bool flipY;

    constexpr std::size_t ledIndex(std::size_t x, std::size_t y, MatrixSize size) const {
        const auto side = sideLength(size);
        if (flipX) x = side - 1 - x;
        if (flipY) y = side - 1 - y;
        std::size_t row = columnMajor ? x : y;
        std::size_t column = columnMajor ? y : x;
        if (serpentine && row % 2 == 1) column = side - 1 - column;
        return row * side + column;
    }
};

void renderScene(const Scene& scene, uint64_t nowMs, MatrixSize size, Frame& frame);

}  // namespace lamp
