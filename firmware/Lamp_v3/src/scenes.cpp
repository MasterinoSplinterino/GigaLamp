#include "scenes.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace lamp {

namespace {
constexpr struct { Effect effect; const char* name; } effectNames[]{
    {Effect::Off, "off"}, {Effect::FireTimer, "timer"}, {Effect::Siren, "siren"},
    {Effect::Gradient, "gradient"}, {Effect::ColorCycle, "color"}, {Effect::Perlin, "perlin"},
    {Effect::Interlude, "interlude"}, {Effect::Comets, "comets"}, {Effect::Rain, "rain"},
    {Effect::Helix, "helix"}, {Effect::Confetti, "confetti"}, {Effect::Particles, "particles"},
    {Effect::Vortex, "vortex"}, {Effect::Lava, "lava"}, {Effect::Pulse, "pulse"},
    {Effect::Sparkler, "sparkler"}, {Effect::Countdown, "countdown"},
    {Effect::Solid, "solid"}, {Effect::Stripe, "stripe"},
};
constexpr struct { ColorTheme theme; const char* name; } colorNames[]{
    {ColorTheme::Blue, "blue"}, {ColorTheme::Cyan, "cyan"}, {ColorTheme::Violet, "violet"},
    {ColorTheme::Sunset, "sunset"}, {ColorTheme::Gold, "gold"}, {ColorTheme::Red, "red"},
    {ColorTheme::Emerald, "emerald"}, {ColorTheme::Rainbow, "rainbow"},
};

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
}  // namespace

const char* effectName(Effect effect) {
    for (const auto& entry : effectNames) {
        if (entry.effect == effect) return entry.name;
    }
    return "off";
}

bool parseEffect(std::string_view name, Effect& effect) {
    for (const auto& entry : effectNames) {
        if (name == entry.name) {
            effect = entry.effect;
            return true;
        }
    }
    return false;
}

uint32_t loopDurationMs(Effect effect) {
    switch (effect) {
    case Effect::Solid: return 0;
    case Effect::Stripe: return 3'200;
    case Effect::Siren: return 3'600;
    case Effect::Comets:
    case Effect::Rain:
    case Effect::Helix: return 6'000;
    case Effect::Pulse: return 6'600;
    case Effect::Gradient:
    case Effect::ColorCycle:
    case Effect::Perlin:
    case Effect::Confetti:
    case Effect::Particles:
    case Effect::Vortex:
    case Effect::Lava:
    case Effect::Sparkler: return 8'000;
    case Effect::Interlude:  // Shuffled continuously, no fixed loop.
    case Effect::Off:
    case Effect::FireTimer:
    case Effect::Countdown: return 0;
    }
    return 0;
}

Rgb testColor(uint32_t color) {
    if (color & kCustomColorFlag) {
        return {static_cast<uint8_t>(color >> 16), static_cast<uint8_t>(color >> 8), static_cast<uint8_t>(color)};
    }
    // Test the three channels independently. Never cycle, even on Rainbow.
    switch (static_cast<ColorTheme>(color)) {
    case ColorTheme::Blue: return {0, 0, 255};
    case ColorTheme::Emerald: return {0, 255, 0};
    case ColorTheme::Red: return {255, 0, 0};
    case ColorTheme::Cyan: return {0, 255, 255};
    case ColorTheme::Violet: return {128, 0, 255};
    case ColorTheme::Sunset: return {255, 0, 128};
    case ColorTheme::Gold: return {255, 160, 0};
    case ColorTheme::Rainbow: return {255, 255, 255};
    }
    return {};
}

bool parseColor(std::string_view value, uint32_t& color) {
    for (const auto& entry : colorNames) {
        if (value == entry.name) {
            color = static_cast<uint32_t>(entry.theme);
            return true;
        }
    }
    if (value.size() == 7 && value[0] == '#') {
        uint32_t rgb = 0;
        for (std::size_t i = 1; i < 7; ++i) {
            const int d = hexDigit(value[i]);
            if (d < 0) return false;
            rgb = (rgb << 4) | static_cast<uint32_t>(d);
        }
        color = kCustomColorFlag | rgb;
        return true;
    }
    return false;
}

void formatColor(uint32_t color, char out[16]) {
    if ((color & kCustomColorFlag) != 0) {
        std::snprintf(out, 16, "#%06lx", static_cast<unsigned long>(color & 0x00ffffffu));
        return;
    }
    for (const auto& entry : colorNames) {
        if (static_cast<uint32_t>(entry.theme) == color) {
            std::strcpy(out, entry.name);
            return;
        }
    }
    std::strcpy(out, "blue");
}

namespace {

using Palette = std::array<Rgb, 4>;
using FirePalette = std::array<Rgb, 3>;

// Flame tint stops: [0] outer edge/tip (hueMask 0), [1] mid flame, [2] hot core (hueMask 36).
constexpr FirePalette kBlueFire{{{0, 32, 212}, {0, 120, 228}, {122, 212, 240}}};
constexpr FirePalette kVioletFire{{{148, 0, 232}, {214, 20, 214}, {255, 134, 240}}};
constexpr FirePalette kRedFire{{{255, 0, 0}, {255, 22, 0}, {255, 108, 28}}};
constexpr FirePalette kFierceRedFire{{{255, 12, 0}, {255, 52, 6}, {255, 184, 96}}};
struct ThemeSpec {
    Rgb dark;
    Rgb low;
    Rgb mid;
    Rgb bright;
    Rgb hot;
    Rgb secondary;
    bool rainbow;
};

constexpr ThemeSpec kThemes[]{
    // Keep blue saturated even when only one or two PWM steps are available.
    {{0, 0, 24}, {0, 0, 132}, {0, 18, 211}, {0, 52, 255}, {0, 80, 255}, {0, 69, 244}, false},
    // Cyan (ocean teal & ice mint)
    {{1, 16, 28}, {0, 74, 128}, {0, 185, 210}, {48, 242, 215}, {198, 255, 245}, {0, 130, 255}, false},
    // Violet (indigo & neon lilac)
    {{12, 3, 34}, {68, 12, 168}, {148, 28, 255}, {228, 86, 255}, {252, 204, 255}, {58, 162, 255}, false},
    // Sunset (twilight indigo -> berry -> coral -> amber)
    {{18, 4, 30}, {96, 14, 168}, {214, 34, 108}, {255, 118, 24}, {255, 224, 128}, {255, 162, 32}, false},
    // Gold (amber & warm champagne)
    {{22, 10, 0}, {132, 52, 0}, {245, 142, 4}, {255, 206, 48}, {255, 248, 188}, {255, 96, 12}, false},
    // Red (crimson & warm ruby)
    {{24, 2, 2}, {132, 6, 14}, {242, 18, 14}, {255, 86, 36}, {255, 210, 168}, {255, 128, 24}, false},
    // Emerald (deep forest & bright mint)
    {{1, 20, 10}, {4, 108, 46}, {0, 204, 96}, {82, 250, 154}, {204, 255, 220}, {0, 212, 198}, false},
    // Rainbow (original multicolor)
    {{5, 0, 16}, {42, 0, 175}, {0, 218, 185}, {255, 152, 16}, {240, 250, 220}, {255, 90, 8}, true},
};

constexpr Palette kAurora{{{1, 0, 16}, {42, 0, 175}, {0, 225, 209}, {210, 255, 164}}};
constexpr Palette kLava{{{2, 0, 0}, {135, 6, 0}, {245, 78, 0}, {255, 215, 58}}};
constexpr Palette kVortex{{{0, 0, 0}, {152, 22, 238}, {0, 215, 255}, {235, 248, 255}}};
constexpr uint32_t kRedTransitionStartMs = 38'000;
constexpr uint32_t kVioletMidMs = 34'000;
constexpr uint32_t kRedStartsMs = 30'000;
constexpr uint32_t kSirenTurnMs = 1'200;
constexpr unsigned kFireMaskRows = 11;
constexpr uint8_t kFireMaxHue = 36;
constexpr uint32_t kFireStepMs = 85;
constexpr uint32_t kSparkStepMs = 65;

// Classic GyverLamp2 fire2D masks (8-column period repeated seamlessly around the cylinder).
constexpr uint8_t kFireValueMask[kFireMaskRows][8] = {
    {8,   0,   0,   0,   0,   0,   0,   8  },
    {16,  0,   0,   0,   0,   0,   0,   16 },
    {32,  0,   0,   0,   0,   0,   0,   32 },
    {64,  0,   0,   0,   0,   0,   0,   64 },
    {96,  32,  0,   0,   0,   0,   32,  96 },
    {128, 64,  32,  0,   0,   32,  64,  128},
    {160, 96,  64,  32,  32,  64,  96,  160},
    {192, 128, 96,  64,  64,  96,  128, 192},
    {255, 160, 128, 96,  96,  128, 160, 255},
    {255, 192, 160, 128, 128, 160, 192, 255},
    {255, 220, 185, 150, 150, 185, 220, 255},
};

constexpr uint8_t kFireHueMask[kFireMaskRows][8] = {
    {8, 16, 32, 36, 36, 32, 16, 8},
    {5, 14, 29, 31, 31, 29, 14, 5},
    {1, 11, 19, 25, 25, 22, 11, 1},
    {1, 8,  13, 19, 25, 19, 8,  1},
    {1, 8,  13, 16, 19, 16, 8,  1},
    {1, 5,  11, 13, 13, 13, 5,  1},
    {1, 5,  11, 11, 11, 11, 5,  1},
    {0, 1,  5,  8,  8,  5,  1,  0},
    {0, 0,  1,  5,  5,  1,  0,  0},
    {0, 0,  0,  1,  1,  0,  0,  0},
    {0, 0,  0,  0,  0,  0,  0,  0},
};

uint8_t mix(uint8_t a, uint8_t b, uint8_t weight) {
    return (a * (255 - weight) + b * weight + 127) / 255;
}

Rgb mix(Rgb a, Rgb b, uint8_t weight) {
    return {mix(a.r, b.r, weight), mix(a.g, b.g, weight), mix(a.b, b.b, weight)};
}

template <std::size_t N>
Rgb sample(const std::array<Rgb, N>& palette, uint8_t position) {
    unsigned scaled = position * (N - 1);
    auto stop = scaled / 255;
    if (stop == N - 1) return palette.back();
    return mix(palette[stop], palette[stop + 1], scaled % 255);
}

uint8_t hash(uint32_t x, uint32_t y, uint32_t seed) {
    uint32_t value = seed ^ (x * 0x9e3779b9u) ^ (y * 0x85ebca6bu);
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    return value >> 24;
}

uint8_t smooth(uint32_t fraction) {
    return (fraction * fraction * (768 - 2 * fraction)) >> 16;
}

// A continuous cycle with smooth peaks, in units of 1/256 turn.
uint8_t wave(uint8_t phase) {
    return smooth(phase < 128 ? phase * 2 : (255 - phase) * 2);
}

Rgb spectrum(uint8_t phase) {
    constexpr Rgb stops[]{{255, 36, 4}, {255, 172, 0}, {65, 244, 4}, {0, 218, 164},
                          {0, 135, 255}, {67, 17, 242}, {228, 8, 179}, {255, 25, 68}};
    const unsigned i = phase / 32;
    return mix(stops[i], stops[(i + 1) % 8], (phase % 32) * 8);
}

uint8_t fireLineSample(unsigned x, uint32_t rowTick, uint32_t seed, uint8_t flare) {
    const unsigned floor = 78 + static_cast<unsigned>(flare) * 64 / 255;
    return static_cast<uint8_t>(floor + hash(x, rowTick, seed) * (255 - floor) / 255);
}

uint8_t fireIntensity(unsigned x, unsigned y, unsigned maskY, uint64_t fireClockMs, uint32_t seed, uint8_t flare) {
    const uint32_t step = static_cast<uint32_t>(fireClockMs / kFireStepMs);
    const uint8_t weight = static_cast<uint8_t>((fireClockMs % kFireStepMs) * 255 / kFireStepMs);
    const uint32_t rowTick = step + 32 - y;
    const int interpolated = mix(fireLineSample(x, rowTick, seed, flare),
                                 fireLineSample(x, rowTick + 1, seed, flare), weight);
    const int rawMask = static_cast<int>(kFireValueMask[maskY][x & 7]);
    const int taper = rawMask >= 255 ? 24 : (maskY >= 9 ? 54 : 96);
    const int mask = rawMask * (255 - static_cast<int>(flare) * taper / 255) / 255;
    const int raw = std::max(0, interpolated - mask);
    return static_cast<uint8_t>(std::min(255, raw + raw * static_cast<int>(flare) / 480));
}

// Gradient noise with a periodic horizontal lattice.
int gradient(uint32_t x, uint32_t y, int dx, int dy, uint32_t seed) {
    uint8_t direction = hash(x, y, seed);
    return ((direction & 1) ? dx : -dx) + ((direction & 2) ? dy : -dy);
}

uint8_t perlin(uint32_t x, uint32_t y, uint32_t seed) {
    // Periodic on a 4x4 lattice (1024x1024 fixed-point units) for seamless cylinder & time loops.
    const uint32_t left = (x >> 8) & 3;
    const uint32_t right = (left + 1) & 3;
    const uint32_t bottom = (y >> 8) & 3;
    const uint32_t top = (bottom + 1) & 3;
    const int dx = x & 255;
    const int dy = y & 255;
    const int sx = smooth(dx);
    const int sy = smooth(dy);
    const int low = gradient(left, bottom, dx, dy, seed) * (255 - sx)
                  + gradient(right, bottom, dx - 256, dy, seed) * sx;
    const int high = gradient(left, top, dx, dy - 256, seed) * (255 - sx)
                   + gradient(right, top, dx - 256, dy - 256, seed) * sx;
    return std::clamp(128 + (low * (255 - sy) + high * sy) / 65'025, 0, 255);
}

ThemeSpec resolveTheme(uint32_t encoded) {
    if ((encoded & kCustomColorFlag) != 0) {
        Rgb base{
            static_cast<uint8_t>((encoded >> 16) & 255),
            static_cast<uint8_t>((encoded >> 8) & 255),
            static_cast<uint8_t>(encoded & 255),
        };
        const uint8_t peak = std::max({base.r, base.g, base.b});
        if (peak < 32) {
            base = {0, 114, 255};
        } else if (peak < 210) {
            base = {
                static_cast<uint8_t>(base.r * 255 / peak),
                static_cast<uint8_t>(base.g * 255 / peak),
                static_cast<uint8_t>(base.b * 255 / peak),
            };
        }
        const Rgb shifted{
            static_cast<uint8_t>(std::min(255, base.r * 3 / 4 + base.b / 3 + 14)),
            static_cast<uint8_t>(std::min(255, base.g * 3 / 4 + base.r / 3 + 14)),
            static_cast<uint8_t>(std::min(255, base.b * 3 / 4 + base.g / 3 + 14)),
        };
        return {
            mix({}, base, 24),
            mix({}, base, 132),
            base,
            mix(base, mix(shifted, {255, 255, 255}, 92), 148),
            mix(base, {255, 255, 255}, 184),
            mix(shifted, {255, 255, 255}, 56),
            false,
        };
    }
    if (encoded < std::size(kThemes)) return kThemes[encoded];
    return kThemes[0];
}

// Smooth 0..255 cyclic palette for gradients, color cycle, confetti, particles, and helix.
Rgb themeCycle(const ThemeSpec& theme, uint8_t phase) {
    if (theme.rainbow) return spectrum(phase);
    const Rgb stops[6]{
        theme.low, theme.mid, theme.bright, theme.hot, theme.bright, theme.mid,
    };
    const unsigned scaled = static_cast<unsigned>(phase) * 6;
    const unsigned i = (scaled / 256) % 6;
    return mix(stops[i], stops[(i + 1) % 6], static_cast<uint8_t>(scaled & 255));
}

// Vivid sparkle tint (avoids near-black stops so confetti & fireflies pop).
Rgb themeSpark(const ThemeSpec& theme, uint8_t phase) {
    if (theme.rainbow) return spectrum(phase);
    const Rgb stops[4]{theme.low, theme.mid, theme.bright, theme.hot};
    return sample(std::array<Rgb, 4>{stops[0], stops[1], stops[2], stops[3]}, phase);
}

void renderPerlin(const Scene& scene, const ThemeSpec& theme, uint64_t elapsedMs, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 8'000;
    const Palette palette = theme.rainbow
        ? kAurora
        : Palette{theme.dark, theme.low, theme.bright, theme.hot};
    const uint32_t t = static_cast<uint32_t>(elapsedMs % kLoopMs);
    const uint32_t drift = t * 1024 / kLoopMs;
    const uint8_t bendTime = static_cast<uint8_t>(t * 512 / kLoopMs);
    for (unsigned y = 0; y < side; ++y) {
        const uint32_t bend = wave(static_cast<uint8_t>(y * 160 / side + bendTime)) / 2;
        for (unsigned x = 0; x < side; ++x) {
            const int value = perlin(x * 1024 / side + drift + bend,
                                     y * 610 / (side - 1) + 1024 - drift, scene.seed);
            const auto contrast = static_cast<uint8_t>(std::clamp(128 + (value - 128) * 2, 0, 255));
            frame[y * side + x] = sample(palette, contrast);
        }
    }
}

// Each lamp reconstructs the same shuffled list from scene time. No
// per-flash messages, mutable random state or dependency on online count.
using HallOrder = std::array<uint8_t, kHallSize>;
HallOrder shuffleHall(uint32_t round, uint32_t seed) {
    HallOrder order{};
    for (unsigned i = 0; i < order.size(); ++i) order[i] = i;
    for (unsigned i = order.size() - 1; i; --i) {
        const unsigned j = hash(round, i, seed) * (i + 1) / 256;
        std::swap(order[i], order[j]);
    }
    return order;
}

HallOrder hallOrder(uint32_t round, uint32_t seed) {
    auto order = shuffleHall(round, seed);
    if (!round) return order;
    const auto previous = shuffleHall(round - 1, seed);
    // Keep at least five beats between starts on a lamp. Only the first
    // six entries ever move, so the preceding tail is known without replay.
    for (unsigned i = 0; i < 4; ++i) {
        const auto first = previous.begin() + 6 + i;
        for (unsigned j = i; j < 6; ++j) {
            if (std::find(first, previous.end(), order[j]) == previous.end()) {
                std::swap(order[i], order[j]);
                break;
            }
        }
    }
    return order;
}

unsigned fadeIntensity(unsigned t, unsigned duration) {
    const uint64_t x = uint64_t(std::min(t, duration)) * 65536 / duration;
    return (x * x * (3 * 65536 - 2 * x) + (1ULL << 31)) >> 32;
}

PulseSample hallPulse(const Scene& scene, uint64_t elapsed) {
    // Hub packs a shared shuffle seed and the lamp's zero-based position.
    const uint32_t seed = scene.seed >> 4;
    const unsigned lamp = (scene.seed & 15) % kHallSize;
    const uint32_t round = elapsed / kRoundMs;
    const unsigned pos = elapsed % kRoundMs;
    // A previous round's last light can still be fading out.
    for (unsigned back = 0; back <= 1 && back <= round; ++back) {
        const auto order = hallOrder(round - back, seed);
        const unsigned index = std::find(order.begin(), order.end(), lamp) - order.begin();
        const uint32_t beat = (round - back) * kHallSize + index;
        const unsigned start = index * kBeatMs + hash(beat, 11, seed) * 160 / 256;
        const unsigned now = pos + back * kRoundMs;
        constexpr unsigned duration = 2000, rise = 800, fall = 1000;
        if (now < start || now >= start + duration) continue;
        const unsigned age = now - start;
        const Rgb color = scene.color == uint32_t(ColorTheme::Rainbow)
            ? spectrum(hash(beat, 12, seed)) : testColor(scene.color);
        return {color, std::min(fadeIntensity(age, rise), fadeIntensity(duration - age, fall))};
    }
    return {};
}

void renderFire(uint64_t elapsedMs, uint32_t remainingMs, uint32_t seed, unsigned side, Frame& frame) {
    // Blue fire -> electric violet bridge -> crimson red at 30s -> blazing fierce red to 0s (no yellow).
    constexpr struct { uint32_t remaining; const FirePalette* colors; } stops[]{
        {kRedTransitionStartMs, &kBlueFire},
        {kVioletMidMs, &kVioletFire},
        {kRedStartsMs, &kRedFire},
        {0, &kFierceRedFire},
    };
    FirePalette palette = kFierceRedFire;
    for (unsigned i = 1; i < std::size(stops); ++i) {
        const auto& from = stops[i - 1];
        const auto& to = stops[i];
        if (remainingMs < to.remaining) continue;
        const auto weight = smooth((from.remaining - std::min(remainingMs, from.remaining)) * 255 /
                                   (from.remaining - to.remaining));
        for (unsigned j = 0; j < palette.size(); ++j) palette[j] = mix((*from.colors)[j], (*to.colors)[j], weight);
        break;
    }

    // Smoothly intensify flame height, speed, brightness, and sparks in the final 30 seconds.
    uint8_t flare = 0;
    if (remainingMs < kVioletMidMs) {
        if (remainingMs >= kRedStartsMs) {
            flare = static_cast<uint8_t>((kVioletMidMs - remainingMs) * 72 / (kVioletMidMs - kRedStartsMs));
        } else {
            flare = static_cast<uint8_t>(72 + (kRedStartsMs - remainingMs) * 183 / kRedStartsMs);
        }
    }
    const uint32_t redElapsed = remainingMs < kRedStartsMs ? (kRedStartsMs - remainingMs) : 0;
    const uint64_t fireClockMs = elapsedMs + (static_cast<uint64_t>(redElapsed) * redElapsed) / 45'000;

    const unsigned flameRows = side == kMaxSide ? kFireMaskRows : 6;
    const unsigned sparkRows = side - flameRows;
    const uint32_t sparkTick = static_cast<uint32_t>(fireClockMs / kSparkStepMs);
    const uint8_t sparkThreshold = static_cast<uint8_t>((side == kMaxSide ? 22 : 30) + flare / 8);
    const uint32_t sparkSeed = seed ^ 0x51a7c3e9u;

    for (unsigned y = 0; y < side; ++y) {
        for (unsigned x = 0; x < side; ++x) {
            Rgb pixel{};
            if (y < flameRows) {
                const unsigned maskY = side == kMaxSide ? y : y * 2;
                const uint8_t value = fireIntensity(x, y, maskY, fireClockMs, seed, flare);
                if (value > 0) {
                    const uint8_t huePos = static_cast<uint8_t>(kFireHueMask[maskY][x & 7] * 255 / kFireMaxHue);
                    pixel = mix({}, sample(palette, huePos), value);
                }
            } else {
                const unsigned age = y - flameRows;
                if (sparkTick >= age) {
                    const uint32_t spawnTick = sparkTick - age;
                    const bool spawned = hash(x, spawnTick, sparkSeed) < sparkThreshold
                                      && (spawnTick == 0 || hash(x, spawnTick - 1, sparkSeed) >= sparkThreshold);
                    if (spawned) {
                        const uint64_t spawnClockMs = static_cast<uint64_t>(spawnTick) * kSparkStepMs;
                        const uint8_t tipValue = fireIntensity(x, flameRows - 1, kFireMaskRows - 1, spawnClockMs, seed, flare);
                        if (tipValue > 0) {
                            const uint8_t sparkBase = static_cast<uint8_t>(std::min(255, 115 + flare / 4 + tipValue * 2));
                            const uint8_t fade = static_cast<uint8_t>(255 - age * (155 - flare / 4) / sparkRows);
                            const uint8_t sparkValue = static_cast<uint8_t>((sparkBase * fade + 127) / 255);
                            const uint8_t sparkHue = static_cast<uint8_t>(std::min<unsigned>(165, 40 + flare / 4 + tipValue));
                            pixel = mix({}, sample(palette, sparkHue), sparkValue);
                        }
                    }
                }
            }
            frame[y * side + x] = pixel;
        }
    }
}

void renderSparkler(uint64_t elapsedMs, uint32_t seed, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 8'000;
    constexpr uint32_t kFallMs = 2'000;
    const uint32_t now = static_cast<uint32_t>(elapsedMs % kLoopMs);
    std::fill_n(frame.begin(), side * side, Rgb{});
    for (unsigned x = 0; x < side; ++x) {
        const uint8_t flicker = 70 + hash(x, now / 50, seed) * 185 / 255;
        for (unsigned y = side - 2; y < side; ++y) {
            frame[y * side + x] = mix({}, {255, 222, 145}, flicker);
        }
        const uint32_t offset = (hash(x, 0, seed) * 8 + x * 137) % kFallMs;
        const uint32_t age = (now + offset) % kFallMs;
        const unsigned y = side - 1 - age * side / kFallMs;
        const uint8_t head = 255 - age * 150 / kFallMs;
        frame[y * side + x] = mix({}, {255, 240, 190}, head);
        for (unsigned trail = 1; trail <= 2 && y + trail < side; ++trail) {
            const auto index = (y + trail) * side + x;
            frame[index] = mix(frame[index], {255, 202, 112}, head / (trail + 1));
        }
    }
}

// Positions are in 1/256 of a pixel. Blend across adjacent LEDs and wrap around the cylinder.
void plotSpark(int x, int y, Rgb color, unsigned side, Frame& frame) {
    const int width = static_cast<int>(side) * 256;
    x = (x % width + width) % width;
    if (y <= -256 || y >= width) return;
    const int row = (y + 256) / 256 - 1;
    const int column = x / 256;
    const int fractionY = y - row * 256;
    const int fractionX = x % 256;
    const int weightsX[]{256 - fractionX, fractionX};
    const int weightsY[]{256 - fractionY, fractionY};
    for (int dy = 0; dy < 2; ++dy) {
        const int iy = row + dy;
        if (iy < 0 || iy >= static_cast<int>(side)) continue;
        for (int dx = 0; dx < 2; ++dx) {
            // Keep a spark visible even when its light is split between LEDs.
            const auto weight = std::min(255, weightsX[dx] * weightsY[dy] / 144);
            const auto light = mix({}, color, weight);
            auto& target = frame[iy * side + (column + dx) % side];
            target = {std::max(target.r, light.r), std::max(target.g, light.g), std::max(target.b, light.b)};
        }
    }
}

void renderCountdown(const Scene& scene, const ThemeSpec& theme, uint32_t elapsedMs, unsigned side, Frame& frame) {
    constexpr uint32_t kSpawnMs = 16;
    constexpr uint32_t kMaxLifeMs = 820;
    constexpr uint32_t kMinLifeMs = 440;
    constexpr int kTrailMs = 38;
    constexpr int kHalfGravity = 4 * 256;  // 8 pixels/s² on a 16×16 matrix.
    constexpr uint8_t kFlare = 96;
    constexpr Rgb kWhite{255, 248, 215};
    constexpr Rgb kGold{255, 177, 42};
    constexpr Rgb kEmber{255, 70, 5};
    constexpr FirePalette kFlame{{kEmber, kGold, kWhite}};
    std::fill_n(frame.begin(), side * side, Rgb{});

    const int scale = static_cast<int>(side);
    const int top = (scale - 1) * 256;
    const unsigned flameRows = side / 2;
    const auto maskRow = [flameRows](unsigned depth) { return depth * (kFireMaskRows - 1) / (flameRows - 1); };
    const uint32_t flameSeed = scene.seed ^ 0x5e6f7a8bu;
    const auto flame = [&](unsigned x, unsigned depth, uint32_t ms) {
        return fireIntensity(x, depth, maskRow(depth), ms, flameSeed, kFlare);
    };
    // The fire's moving heat rows start at the upper rim and advance down the cylinder.
    for (unsigned depth = 0; depth < flameRows; ++depth) {
        const unsigned y = side - 1 - depth;
        for (unsigned x = 0; x < side; ++x) {
            const uint8_t hue = kFireHueMask[maskRow(depth)][x & 7] * 255 / kFireMaxHue;
            frame[y * side + x] = mix({}, sample(kFlame, hue), flame(x, depth, elapsedMs));
        }
    }

    const uint32_t oldestTick = (elapsedMs - std::min(elapsedMs, kMaxLifeMs)) / kSpawnMs;
    // Recreate recent emissions from scene time so a lamp can join at any frame.
    for (uint32_t tick = oldestTick; tick <= elapsedMs / kSpawnMs; ++tick) {
        const uint32_t born = tick * kSpawnMs;
        const int progress = uint64_t(born) * 110 / scene.durationMs;
        if (hash(tick, 0, scene.seed) >= 105 + progress) continue;
        const int age = elapsedMs - born;
        const int life = kMinLifeMs + hash(tick, 1, scene.seed) * (kMaxLifeMs - kMinLifeMs) / 255;
        if (age >= life) continue;

        const int origin = hash(tick, 2, scene.seed) * scale;
        const unsigned column = ((origin + 128) / 256) % side;
        unsigned tip = flameRows - 1;
        while (tip > 0 && flame(column, tip, born) < 38) --tip;
        const int vx = (int(hash(tick, 3, scene.seed)) - 128) * 18;
        const int vy = 256 * (8 + hash(tick, 4, scene.seed) * 10 / 255 + progress / 32);
        const auto accent = hash(tick, 5, scene.seed);
        const Rgb gold = accent < 64 ? mix(kGold, themeSpark(theme, accent), 96) : kGold;
        const auto cooled = mix(kEmber, gold, (life - age) * 255 / life);
        const int brightness = 255 - age * age * 255 / (life * life);
        for (int trail = 0; trail < 3; ++trail) {
            const int t = age - trail * kTrailMs;
            if (t < 0) break;
            const int x = origin + vx * t * scale / (1'000 * 16);
            const int fall = vy * t / 1'000 + kHalfGravity * t * t / 1'000'000;
            const int y = top - static_cast<int>(tip) * 256 - fall * scale / 16;
            const int fade = brightness * (255 - trail * 78) / 255;
            const int heat = std::max(0, 255 - age * 255 / 300 - trail * 102);
            plotSpark(x, y, mix({}, mix(cooled, kWhite, heat), fade), side, frame);
        }
    }

    // Stretch the fire and sparks downward as more of the cylinder is revealed.
    const int height = static_cast<uint64_t>(elapsedMs) * (scale * 256) / scene.durationMs;
    const int span = std::clamp(height, 256, top);
    // In-place resampling is safe from top to bottom: all samples are at or below their destination.
    for (int depth = 0; depth < scale; ++depth) {
        const auto row = frame.begin() + (scale - 1 - depth) * scale;
        const int coverage = std::clamp(height - depth * 256, 0, 256);
        if (coverage == 0) {
            std::fill_n(row, side, Rgb{});
            continue;
        }
        const int source = depth * 256 * top / span;
        const auto upper = frame.begin() + (scale - 1 - source / 256) * scale;
        const auto lower = upper == frame.begin() ? upper : upper - scale;
        const uint8_t fraction = source % 256;
        const uint8_t intensity = smooth(coverage * 255 / 256);
        for (unsigned x = 0; x < side; ++x) {
            row[x] = mix({}, mix(upper[x], lower[x], fraction), intensity);
        }
    }
}

// Rotating beacon: a red beam and a blue beam on opposite sides sweep around the cylinder.
void renderSiren(uint64_t elapsedMs, unsigned side, Frame& frame) {
    constexpr int circle = kMaxSide * 256;
    const int center = (elapsedMs % kSirenTurnMs) * circle / kSirenTurnMs;
    const auto beam = [](int distance) {
        const int linear = std::max(0, 255 - distance / 3);
        return static_cast<uint8_t>((linear * linear + 127) / 255);
    };
    for (unsigned x = 0; x < side; ++x) {
        const int position = x * circle / side;
        const int delta = std::abs(position - center);
        const int oppositeDelta = std::abs(position - (center + circle / 2) % circle);
        const int distance = std::min(delta, circle - delta);
        const int oppositeDistance = std::min(oppositeDelta, circle - oppositeDelta);
        const auto red = beam(distance);
        const auto blue = beam(oppositeDistance);
        for (unsigned y = 0; y < side; ++y) {
            frame[y * side + x] = {red, 0, blue};
        }
    }
}

void renderConfetti(const ThemeSpec& theme, uint64_t elapsedMs, uint32_t seed, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 8'000;
    const uint32_t loopTime = static_cast<uint32_t>(elapsedMs % kLoopMs);
    for (unsigned y = 0; y < side; ++y) {
        for (unsigned x = 0; x < side; ++x) {
            // Sub-periods (2000ms or 1600ms) divide kLoopMs evenly so confetti loops seamlessly.
            const uint32_t period = (hash(x, y, seed ^ 0x1a2b3c4du) & 1) ? 2'000u : 1'600u;
            const uint32_t offset = static_cast<uint32_t>(hash(x, y, seed ^ 0x5e6f7a8bu)) * kLoopMs / 256;
            const uint32_t local = (loopTime + offset) % kLoopMs;
            const uint32_t cycle = local / period;
            const uint32_t age = local % period;
            Rgb pixel{};
            if (age < 920 && hash(x + y * 17, cycle, seed ^ 0x91c4e2a1u) < 104) {
                uint8_t brightness = 0;
                if (age < 60) {
                    brightness = static_cast<uint8_t>(age * 255 / 60);
                } else {
                    const uint32_t linear = (920 - age) * 255 / 860;
                    brightness = static_cast<uint8_t>((linear * linear) / 255);
                }
                const Rgb tint = themeSpark(theme, hash(x * 3 + y * 19, cycle, seed ^ 0x3b71d5f3u));
                pixel = mix({}, tint, brightness);
            }
            frame[y * side + x] = pixel;
        }
    }
}

void renderParticles(const ThemeSpec& theme, uint64_t elapsedMs, uint32_t seed, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 8'000;
    std::fill_n(frame.begin(), side * side, Rgb{});
    const unsigned count = side == kMaxSide ? 8 : 5;
    const int span = static_cast<int>(side) * 256;
    const int yMargin = 128;
    const int ySpan = std::max(256, static_cast<int>(side - 1) * 256 - yMargin * 2);
    constexpr uint8_t trailWeights[6]{255, 220, 178, 134, 92, 52};
    const uint32_t nowLoop = static_cast<uint32_t>(elapsedMs % kLoopMs);

    for (unsigned p = 0; p < count; ++p) {
        const uint32_t ps = seed ^ (p * 0x45d9f3bu + 0x27d4eb2du);
        const uint32_t xTurns = 1 + (hash(p, 0, ps) % 2);
        const uint32_t yFreqA = 1 + (hash(p, 1, ps) % 3);
        const uint32_t yFreqB = 2 + (hash(p, 2, ps) % 3);
        const uint32_t xPhase = static_cast<uint32_t>(hash(p, 3, ps)) * static_cast<uint32_t>(span) / 256;
        const uint32_t yPhaseA = hash(p, 4, ps);
        const uint32_t yPhaseB = hash(p, 5, ps);
        const bool reverse = (p & 1) != 0;
        const Rgb baseColor = themeSpark(theme, static_cast<uint8_t>(p * 32 + nowLoop * 256 / kLoopMs));

        for (unsigned step = 0; step < 6; ++step) {
            const uint32_t t = (nowLoop + kLoopMs - step * 55) % kLoopMs;
            const int drift = static_cast<int>((static_cast<uint64_t>(t) * xTurns * span / kLoopMs + xPhase)
                                               % static_cast<uint64_t>(span));
            const int wobble = (static_cast<int>(wave(static_cast<uint8_t>(t * 512 / kLoopMs + yPhaseA))) - 128) * 2;
            const int px = ((reverse ? span - drift : drift) + wobble + span * 4) % span;
            const int waveY = (static_cast<int>(wave(static_cast<uint8_t>(t * 256 * yFreqA / kLoopMs + yPhaseA))) * 2
                             + static_cast<int>(wave(static_cast<uint8_t>(t * 256 * yFreqB / kLoopMs + yPhaseB)))) / 3;
            const int py = yMargin + waveY * ySpan / 255;

            const int cx = px / 256;
            const int cy = py / 256;
            const Rgb tint = step == 0 ? mix(baseColor, theme.hot, 120) : baseColor;
            for (int dy = -1; dy <= 1; ++dy) {
                const int iy = cy + dy;
                if (iy < 0 || iy >= static_cast<int>(side)) continue;
                const int distY = std::abs(iy * 256 + 128 - py);
                for (int dx = -1; dx <= 1; ++dx) {
                    const int ix = (cx + dx + static_cast<int>(side)) % static_cast<int>(side);
                    int distX = std::abs(ix * 256 + 128 - px);
                    distX = std::min(distX, span - distX);
                    const int dist = distX + distY;
                    const int falloff = 390 - dist;
                    if (falloff <= 0) continue;
                    const uint8_t energy = static_cast<uint8_t>(std::min(255, falloff * trailWeights[step] / 256));
                    const Rgb light = mix({}, tint, energy);
                    Rgb& target = frame[static_cast<unsigned>(iy) * side + static_cast<unsigned>(ix)];
                    target = {std::max(target.r, light.r), std::max(target.g, light.g), std::max(target.b, light.b)};
                }
            }
        }
    }
}

void renderVortex(const ThemeSpec& theme, uint64_t elapsedMs, uint32_t seed, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 8'000;
    const Palette palette = theme.rainbow
        ? kVortex
        : Palette{Rgb{}, theme.low, theme.bright, theme.hot};
    const unsigned strands = side == kMaxSide ? 2 : 1;
    const int circle = static_cast<int>(side) * 256;
    const int halfWidth = side == kMaxSide ? 640 : 440;
    const uint32_t t = static_cast<uint32_t>(elapsedMs % kLoopMs);
    const uint32_t rise = t * 1024 / kLoopMs;
    const uint32_t spin = static_cast<uint32_t>(static_cast<uint64_t>(t) * circle / kLoopMs);

    for (unsigned y = 0; y < side; ++y) {
        int centers[2]{};
        for (unsigned k = 0; k < strands; ++k) {
            const uint32_t ny = y * 190 / std::max(1u, side - 1) + rise;
            const int sway = static_cast<int>(perlin(k * 512 + rise, ny, seed ^ (k * 0x6b2f19u))) - 128;
            const int base = static_cast<int>((spin + y * 240 / side + k * static_cast<unsigned>(circle / 2))
                                              % static_cast<unsigned>(circle));
            centers[k] = (base + sway * 7 + circle * 4) % circle;
        }
        for (unsigned x = 0; x < side; ++x) {
            const int pos = static_cast<int>(x) * 256;
            int peak = 0;
            for (unsigned k = 0; k < strands; ++k) {
                int delta = std::abs(pos - centers[k]);
                delta = std::min(delta, circle - delta);
                const int intensity = 255 - delta * 255 / halfWidth;
                if (intensity > peak) peak = intensity;
            }
            frame[y * side + x] = sample(palette, static_cast<uint8_t>(std::clamp(peak, 0, 255)));
        }
    }
}

void renderLava(const Scene& scene, const ThemeSpec& theme, uint64_t elapsedMs, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 8'000;
    const Palette palette = theme.rainbow
        ? kLava
        : Palette{mix({}, theme.dark, 110), theme.low, theme.mid, theme.hot};
    const uint32_t t = static_cast<uint32_t>(elapsedMs % kLoopMs);
    const uint32_t rise = t * 1024 / kLoopMs;
    const uint8_t shearTime = static_cast<uint8_t>(t * 256 / kLoopMs);
    for (unsigned y = 0; y < side; ++y) {
        const uint32_t shear = wave(static_cast<uint8_t>(y * 136 / side + shearTime)) / 3;
        for (unsigned x = 0; x < side; ++x) {
            const int value = perlin(x * 1024 / side + shear,
                                     y * 700 / (side - 1) + 1024 - rise,
                                     scene.seed ^ 0x7c3e91a5u);
            const auto contrast = static_cast<uint8_t>(std::clamp(108 + (value - 128) * 9 / 5, 0, 255));
            frame[y * side + x] = sample(palette, contrast);
        }
    }
}

void renderBank(Effect effect, const ThemeSpec& theme, uint64_t elapsedMs, uint32_t seed, unsigned side, Frame& frame) {
    constexpr uint32_t kLoopMs = 6'000;
    const uint32_t t = static_cast<uint32_t>(elapsedMs % kLoopMs);
    const uint8_t orbit = static_cast<uint8_t>(t * 512 / kLoopMs);
    const uint8_t cometWave = static_cast<uint8_t>(t * 256 / kLoopMs);
    const Rgb cometA = theme.rainbow ? Rgb{12, 210, 255} : theme.mid;
    const Rgb cometB = theme.rainbow ? Rgb{255, 90, 8} : theme.secondary;
    const Rgb cometCore = theme.rainbow ? Rgb{255, 248, 200} : theme.hot;
    const Rgb rainLow = theme.rainbow ? Rgb{0, 175, 70} : theme.mid;
    const Rgb rainHigh = theme.rainbow ? Rgb{148, 255, 226} : theme.hot;
    for (unsigned x = 0; x < side; ++x) {
        const unsigned u = x * 256 / side;
        const auto lane = hash(x, 0, seed);
        const uint32_t rainDrops = 3 + (lane % 4);  // 3..6 full drops per 6s loop
        const uint32_t rainPhase = t * rainDrops * 256 / kLoopMs;
        for (unsigned y = 0; y < side; ++y) {
            const unsigned v = y * 255 / (side - 1);
            Rgb pixel{};
            switch (effect) {
            case Effect::Comets: {
                // Two counter-rotating heads leave tapered trails at different heights.
                for (unsigned n = 0; n < 2; ++n) {
                    const uint8_t tail = n ? u + orbit + 95 : orbit - u;
                    const int center = (n ? 165 : 62) + wave(static_cast<uint8_t>(u + cometWave)) / 5;
                    const int trail = tail > 234 ? (256 - tail) * 3 : std::max(0, int(tail) - 12);
                    const int glow = 255 - trail * 2 - std::abs(int(v) - center) * 3;
                    if (glow > 0) {
                        const Rgb tint = mix(n ? cometB : cometA, cometCore, std::max(0, glow - 200) * 3);
                        const Rgb light = mix({}, tint, glow);
                        pixel = {std::max(pixel.r, light.r), std::max(pixel.g, light.g), std::max(pixel.b, light.b)};
                    }
                }
                break;
            }
            case Effect::Rain: {
                const uint8_t tail = static_cast<uint8_t>((y * 256 / side) + rainPhase + lane);
                const auto light = std::max(0, 255 - 4 * int(tail));
                pixel = mix({}, mix(rainLow, rainHigh, light), light);
                break;
            }
            case Effect::Helix: {
                const uint8_t twist = u + v + orbit;
                const int ridge = std::max(0, (int(wave(twist * 2)) - 92) * 255 / 163);
                pixel = mix({}, themeCycle(theme, twist + 48), ridge);
                break;
            }
            default: break;
            }
            frame[y * side + x] = pixel;
        }
    }
}

}  // namespace

GradientPalette gradientPalette(uint32_t color) {
    const auto theme = resolveTheme(color);
    if (theme.rainbow) {
        return {{{{20, 12, 130}, {96, 14, 175}, {195, 22, 118}, {248, 72, 24},
                  {255, 168, 18}, {235, 62, 58}, {132, 16, 142}, {14, 58, 168}}}, 8};
    }
    return {{{theme.low, theme.mid, theme.bright, theme.hot, theme.bright, theme.mid}}, 6};
}

void renderGradient(Frame& frame, MatrixSize size, const Scene& scene, uint64_t nowMs,
                    const GradientPalette& palette, const uint8_t* order) {
    const auto side = sideLength(size);
    const auto period = loopDurationMs(scene.effect);
    const auto elapsed = nowMs >= scene.startMs ? nowMs - scene.startMs : 0;
    const unsigned phase = (elapsed % period) * 65536 / period;
    const unsigned span = scene.effect == Effect::Gradient ? 92 * 256 : 0;
    for (unsigned y = 0; y < side; ++y) {
        const unsigned pos = ((phase + y * span / (side - 1)) & 65535) * palette.count;
        const unsigned stop = pos >> 16;
        Rgb a = palette.stops[stop], b = palette.stops[(stop + 1) % palette.count];
        // Move along the line between two representable colours. A row can
        // contain only neighbouring steps, including at the loop boundary.
        const unsigned steps = std::max({1, std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
        unsigned weight = pos & 65535;
        if (palette.blendLimit < 65536) {
            // A two-stop out-and-back cycle with only a fraction of a step available.
            if (stop) {
                std::swap(a, b);
                weight = 65536 - weight;
            }
            weight = weight * palette.blendLimit >> 16;
        }
        const unsigned target = weight * steps;
        const auto colorAt = [&](unsigned t) {
            const auto channel = [&](unsigned from, unsigned to) {
                return static_cast<uint8_t>((from * (steps - t) + to * t + steps / 2) / steps);
            };
            return Rgb{channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b)};
        };
        const auto low = colorAt(target >> 16), high = colorAt(std::min(steps, (target >> 16) + 1));
        const unsigned extra = ((target & 65535) * side * side + 32768) >> 16;
        for (unsigned x = 0; x < side; ++x) {
            const unsigned i = y * side + x;
            frame[i] = (order ? order[i] < extra : (target & 65535) >= 32768) ? high : low;
        }
    }
}

PulseSample samplePulse(const Scene& scene, uint64_t nowMs) {
    constexpr unsigned fade = 1500, hold = 3000;
    const auto elapsed = nowMs >= scene.startMs ? nowMs - scene.startMs : 0;
    if (scene.effect == Effect::Interlude) return hallPulse(scene, elapsed);
    const auto period = loopDurationMs(Effect::Pulse);
    const unsigned pos = elapsed % period;
    const unsigned remaining = pos < 2 * fade + hold ? 2 * fade + hold - pos : 0;
    const unsigned t = std::min({pos, fade, remaining});
    const unsigned intensity = fadeIntensity(t, fade);
    const auto theme = resolveTheme(scene.color);
    const Rgb peak = theme.rainbow ? spectrum(static_cast<uint8_t>((elapsed / period) * 47)) : theme.mid;
    return {peak, intensity};
}

void Playback::start(Scene scene) {
    base = scene;
    interlude.effect = Effect::Off;
}

uint32_t Playback::remainingMs(uint64_t nowMs) const {
    if (base.effect != Effect::FireTimer && base.effect != Effect::Countdown) return 0;
    const uint64_t elapsed = nowMs >= base.startMs ? nowMs - base.startMs : 0;
    return elapsed < base.durationMs ? base.durationMs - elapsed : 0;
}

Scene Playback::visibleScene(uint64_t nowMs) const {
    const bool alarm = (base.effect == Effect::FireTimer || base.effect == Effect::Countdown) && remainingMs(nowMs) == 0;
    const uint64_t deadline = base.startMs + base.durationMs;
    if (interlude.effect == Effect::Interlude && nowMs >= interlude.startMs
        && nowMs - interlude.startMs < kInterludeMs && (!alarm || interlude.startMs >= deadline)) {
        return interlude;
    }
    if (alarm && base.effect == Effect::Countdown) {
        return {Effect::Interlude, deadline, kDefaultTimerMs,
                base.interludeSeed ? base.interludeSeed : base.seed, base.color};
    }
    if (alarm) return {Effect::Siren, deadline};
    return base;
}

void renderScene(const Scene& scene, uint64_t nowMs, MatrixSize size, Frame& frame) {
    uint64_t elapsedMs = nowMs >= scene.startMs ? nowMs - scene.startMs : 0;
    const auto side = sideLength(size);
    const ThemeSpec theme = resolveTheme(scene.color);
    switch (scene.effect) {
    case Effect::Solid:
        std::fill_n(frame.begin(), side * side, testColor(scene.color));
        break;
    case Effect::Stripe: {
        const auto period = loopDurationMs(scene.effect);
        const unsigned x = (elapsedMs % period) * side / period;
        const auto color = testColor(scene.color);
        std::fill_n(frame.begin(), side * side, Rgb{});
        for (unsigned y = 0; y < side; ++y) frame[y * side + x] = color;
        break;
    }
    case Effect::Off:
        std::fill_n(frame.begin(), side * side, Rgb{});
        break;
    case Effect::FireTimer:
        if (elapsedMs < scene.durationMs) {
            renderFire(elapsedMs, scene.durationMs - elapsedMs, scene.seed, side, frame);
        } else {
            renderSiren(elapsedMs - scene.durationMs, side, frame);
        }
        break;
    case Effect::Countdown: {
        if (elapsedMs < scene.durationMs) {
            renderCountdown(scene, theme, elapsedMs, side, frame);
        } else {
            const auto interlude = Playback{scene}.visibleScene(nowMs);
            renderScene(interlude, nowMs, size, frame);
        }
        break;
    }
    case Effect::Siren:
        renderSiren(elapsedMs, side, frame);
        break;
    case Effect::Gradient:
    case Effect::ColorCycle:
        renderGradient(frame, size, scene, nowMs, gradientPalette(scene.color));
        break;
    case Effect::Perlin:
        renderPerlin(scene, theme, elapsedMs, side, frame);
        break;
    case Effect::Comets:
    case Effect::Rain:
    case Effect::Helix:
        renderBank(scene.effect, theme, elapsedMs, scene.seed, side, frame);
        break;
    case Effect::Confetti:
        renderConfetti(theme, elapsedMs, scene.seed, side, frame);
        break;
    case Effect::Particles:
        renderParticles(theme, elapsedMs, scene.seed, side, frame);
        break;
    case Effect::Vortex:
        renderVortex(theme, elapsedMs, scene.seed, side, frame);
        break;
    case Effect::Lava:
        renderLava(scene, theme, elapsedMs, side, frame);
        break;
    case Effect::Interlude:
    case Effect::Pulse: {
        const auto pulse = samplePulse(scene, nowMs);
        const auto weight = static_cast<uint8_t>((pulse.intensity * 255 + 32768) >> 16);
        std::fill_n(frame.begin(), side * side, mix({}, pulse.peak, weight));
        break;
    }
    case Effect::Sparkler:
        renderSparkler(elapsedMs, scene.seed, side, frame);
        break;
    }
}

}  // namespace lamp
