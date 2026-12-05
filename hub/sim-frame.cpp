#include "scenes.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// Persistent stdin/stdout frame renderer for the 10-lamp simulator.
// Input line: <effect> <elapsedMs> <durationMs> <seed> <palette> <brightness>
// Output: 768 raw RGB bytes (16x16, brightness-scaled) per line.
int main() {
    char line[256];
    lamp::Frame frame{};
    unsigned char out[lamp::kMaxPixelCount * 3];
    static_assert(sizeof(lamp::Rgb) == 3);

    while (std::fgets(line, sizeof(line), stdin)) {
        char effName[32]{};
        char palName[32]{};
        unsigned long long elapsed = 0;
        unsigned long duration = lamp::kDefaultTimerMs;
        unsigned long seed = 1723;
        unsigned brightness = 255;
        lamp::Effect effect = lamp::Effect::Off;
        uint32_t color = lamp::kDefaultColor;

        if (std::sscanf(line, "%31s %llu %lu %lu %31s %u",
                        effName, &elapsed, &duration, &seed, palName, &brightness) >= 5) {
            lamp::parseEffect(effName, effect);
            lamp::parseColor(palName, color);
        }
        if (brightness > 255) brightness = 255;

        lamp::Scene scene{effect, 0, static_cast<uint32_t>(duration), static_cast<uint32_t>(seed), color};
        lamp::renderScene(scene, static_cast<uint64_t>(elapsed), lamp::MatrixSize::Side16, frame);

        // Apply gentle visual curve so dim brightness settings remain readable on screen while still reflecting changes.
        const unsigned gain = brightness == 0 ? 0 : (72 + brightness * 183 / 255);
        for (std::size_t i = 0; i < lamp::kMaxPixelCount; ++i) {
            out[i * 3 + 0] = static_cast<unsigned char>((frame[i].r * gain + 127) / 255);
            out[i * 3 + 1] = static_cast<unsigned char>((frame[i].g * gain + 127) / 255);
            out[i * 3 + 2] = static_cast<unsigned char>((frame[i].b * gain + 127) / 255);
        }
        if (std::fwrite(out, 1, sizeof(out), stdout) != sizeof(out)) return 1;
        std::fflush(stdout);
    }
    return 0;
}
