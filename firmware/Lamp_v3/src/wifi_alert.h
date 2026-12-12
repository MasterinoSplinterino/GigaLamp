#pragma once

#include "brightness.h"

namespace lamp {

enum class WifiLink : uint8_t { Standalone, Offline, Connected };

// Sample once per frame. Repeated connection attempts must not restart the
// grace interval. A local AP without a configured station never alerts.
class WifiAlert {
public:
    void update(WifiLink link, uint64_t now) {
        if (link != WifiLink::Offline) {
            deadline = 0;
            wasConnected = link == WifiLink::Connected;
        } else if (!deadline) {
            deadline = now + (wasConnected ? 5000 : 15000);
        }
    }

    bool active(uint64_t now) const { return deadline && now >= deadline; }

    PixelScale render(Frame& frame, MatrixSize size, uint8_t brightness,
                      uint64_t now, BrightnessLimiter& limiter) const {
        // Rows are specified top first. Matrix layout and rotation are applied
        // once by showFrame, just as they are for the main scene.
        constexpr uint16_t icon16[] = {
            0x0000, 0x07e0, 0x1ff8, 0x381c, 0x6006, 0x43c2, 0x0ff0,
            0x1818, 0x1008, 0x03c0, 0x0240, 0x0000, 0x0180, 0x0000
        };
        constexpr uint16_t icon8[] = {0x3c, 0x42, 0x99, 0x24, 0x00, 0x18};
        constexpr Rgb amber{255, 150, 0};
        const unsigned side = sideLength(size);
        const auto* icon = size == MatrixSize::Side16 ? icon16 : icon8;
        const bool on = (now - deadline) % 1400 < 800;
        std::fill_n(frame.begin(), 2 * side, Rgb{255, 0, 0});
        for (unsigned y = 2; y < side; ++y) {
            const unsigned mask = on ? icon[side - 1 - y] : 0;
            for (unsigned x = 0; x < side; ++x) {
                frame[y * side + x] = (mask & (1u << x)) ? amber : Rgb{};
            }
        }
        // Both blink phases use the same conservative full-amber budget.
        return limiter.prepareTest(amber, size, brightness);
    }

private:
    uint64_t deadline = 0;
    bool wasConnected = false;
};

}  // namespace lamp
