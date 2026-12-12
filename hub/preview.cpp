#include "scenes.h"
#include <cstdio>
#include <string_view>

int main(int argc, char** argv) {
    lamp::Effect effect;
    if ((argc != 3 && argc != 4) || !lamp::parseEffect(argv[1], effect)) return 1;
    uint32_t color = lamp::kDefaultColor;
    if (argc == 4 && !lamp::parseColor(argv[3], color)) return 1;
    const auto size = std::string_view(argv[2]) == "8" ? lamp::MatrixSize::Side8 : lamp::MatrixSize::Side16;
    const unsigned side = lamp::sideLength(size);
    const unsigned loop = effect == lamp::Effect::Interlude ? 3 * lamp::kRoundMs : lamp::loopDurationMs(effect);
    const unsigned duration = effect == lamp::Effect::FireTimer ? 53000
        : (effect == lamp::Effect::Countdown ? lamp::kCountdownMs + 3 * lamp::kRoundMs : (loop ? loop : 8000));
    lamp::Scene scene{effect, 0, effect == lamp::Effect::Countdown ? lamp::kCountdownMs : 50000, 1723, color};
    lamp::Frame frame{};
    static_assert(sizeof(lamp::Rgb) == 3);
    for (unsigned ms = 0; ms < duration; ms += 50) {
        lamp::renderScene(scene, ms, size, frame);
        if (std::fwrite(frame.data(), sizeof(lamp::Rgb), side * side, stdout) != side * side) return 1;
    }
}
