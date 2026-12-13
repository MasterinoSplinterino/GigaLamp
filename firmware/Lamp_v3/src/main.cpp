#include "scenes.h"
#include "brightness.h"
#include "web.h"
#include "hub.h"
#include "ota.h"

#include <atomic>
#include <charconv>
#include <cstdio>
#include <optional>
#include <string_view>

#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

namespace {

using lamp::Effect;
using lamp::MatrixSize;
using lamp::Scene;

constexpr int64_t kFrameIntervalUs = 1'000'000 / 30;
constexpr uint32_t kFireSeed = 1723;
constexpr int kMaxTimerSeconds = 24 * 60 * 60;
constexpr uint8_t kDefaultBrightness = CONFIG_LAMP_BRIGHTNESS;
lamp::BrightnessLimiter limiter{CONFIG_LAMP_MAX_BRIGHTNESS, CONFIG_LAMP_LED_MA, kDefaultBrightness};
std::atomic<unsigned> estimatedLedMa{0};
// Last frame handed to the driver, packed as 0xRRGGBB or a nonuniform marker.
std::atomic<uint32_t> uniformRgb{kMixedRgb};
std::atomic<unsigned> litPixels{0};
std::atomic<uint32_t> framesShown{0};
constexpr char kHelp[] = "Commands: timer [seconds], countdown, interlude, perlin, gradient, color, solid, stripe, pulse, sparkler, siren, comets, rain, helix, confetti, particles, vortex, lava, off, palette [blue|cyan|violet|sunset|gold|red|emerald|rainbow|#rrggbb], matrix [8x8|16x16], brightness [1-255], frame, status, version, wifi, join <JSON>, help";
constexpr char kSettingsNamespace[] = "lamp";
constexpr char kMatrixSizeKey[] = "matrix_side";
constexpr char kBrightnessKey[] = "brightness";
constexpr char kPaletteKey[] = "palette";
constexpr char kOrientationKey[] = "orientation";
lamp::Playback playback{{Effect::Gradient, 0}};
MatrixSize matrixSize = MatrixSize::Side16;
uint8_t brightness = kDefaultBrightness;
std::atomic<uint8_t> orientation{0};
uint32_t activeColor = lamp::kDefaultColor;
SemaphoreHandle_t stateMutex;
std::optional<HubShow> pendingShow;
HubRevision receivedRevision{};
HubRevision displayedRevision{};
uint64_t lastHubContactMs = 0;
bool serialFrameRequested = false;
lamp::WifiAlert wifiAlert;

struct StateLock {
    StateLock() { xSemaphoreTake(stateMutex, portMAX_DELAY); }
    ~StateLock() { xSemaphoreGive(stateMutex); }
    StateLock(const StateLock&) = delete;
    StateLock& operator=(const StateLock&) = delete;
};

constexpr lamp::MatrixLayout kLayout{
#ifdef CONFIG_LAMP_SERPENTINE
    .serpentine = true,
#else
    .serpentine = false,
#endif
#ifdef CONFIG_LAMP_COLUMN_MAJOR
    .columnMajor = true,
#else
    .columnMajor = false,
#endif
#ifdef CONFIG_LAMP_FLIP_X
    .flipX = true,
#else
    .flipX = false,
#endif
#ifdef CONFIG_LAMP_FLIP_Y
    .flipY = true,
#else
    .flipY = false,
#endif
};

MatrixSize loadMatrixSize() {
    uint8_t side = lamp::kMaxSide;
    esp_err_t error = nvs_flash_init();
    if (error == ESP_OK) {
        nvs_handle_t handle;
        error = nvs_open(kSettingsNamespace, NVS_READONLY, &handle);
        if (error == ESP_OK) {
            error = nvs_get_u8(handle, kMatrixSizeKey, &side);
            nvs_close(handle);
        }
    }
    if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
        std::printf("Matrix setting unavailable (%s)\n", esp_err_to_name(error));
    }
    return error == ESP_OK && side == lamp::sideLength(MatrixSize::Side8)
        ? MatrixSize::Side8 : MatrixSize::Side16;
}

void loadBrightness() {
    nvs_handle_t handle;
    auto error = nvs_open(kSettingsNamespace, NVS_READONLY, &handle);
    if (error == ESP_OK) {
        error = nvs_get_u8(handle, kBrightnessKey, &brightness);
        nvs_close(handle);
    }
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        brightness = kDefaultBrightness;
    } else if (error != ESP_OK) {
        std::printf("Brightness setting unavailable (%s)\n", esp_err_to_name(error));
        brightness = kDefaultBrightness;
    }
    if (brightness == 0) brightness = kDefaultBrightness;
}

void loadOrientation() {
    nvs_handle_t handle;
    uint8_t saved = 0;
    if (nvs_open(kSettingsNamespace, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, kOrientationKey, &saved);
        nvs_close(handle);
    }
    orientation = saved & 7;
}

void saveOrientation(uint8_t value) {
    nvs_handle_t handle;
    auto error = nvs_open(kSettingsNamespace, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_u8(handle, kOrientationKey, value);
        if (error == ESP_OK) error = nvs_commit(handle);
        nvs_close(handle);
    }
    if (error != ESP_OK) std::printf("Could not save orientation (%s)\n", esp_err_to_name(error));
}

esp_err_t saveMatrixSize(MatrixSize size) {
    nvs_handle_t handle;
    esp_err_t error = nvs_open(kSettingsNamespace, NVS_READWRITE, &handle);
    if (error != ESP_OK) return error;
    error = nvs_set_u8(handle, kMatrixSizeKey, lamp::sideLength(size));
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    return error;
}

void loadPalette() {
    nvs_handle_t handle;
    auto error = nvs_open(kSettingsNamespace, NVS_READONLY, &handle);
    uint32_t saved = lamp::kDefaultColor;
    if (error == ESP_OK) {
        error = nvs_get_u32(handle, kPaletteKey, &saved);
        nvs_close(handle);
    }
    if (error == ESP_OK) {
        char formatted[16]{};
        lamp::formatColor(saved, formatted);
        uint32_t validated = lamp::kDefaultColor;
        activeColor = lamp::parseColor(formatted, validated) ? validated : lamp::kDefaultColor;
    } else {
        activeColor = lamp::kDefaultColor;
    }
}

esp_err_t savePalette(uint32_t value) {
    nvs_handle_t handle;
    esp_err_t error = nvs_open(kSettingsNamespace, NVS_READWRITE, &handle);
    if (error != ESP_OK) return error;
    error = nvs_set_u32(handle, kPaletteKey, value);
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    return error;
}

esp_err_t saveBrightness(uint8_t value) {
    nvs_handle_t handle;
    esp_err_t error = nvs_open(kSettingsNamespace, NVS_READWRITE, &handle);
    if (error != ESP_OK) return error;
    error = nvs_set_u8(handle, kBrightnessKey, value);
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    return error;
}

void printMatrixSize(MatrixSize size) {
    unsigned side = lamp::sideLength(size);
    std::printf("Matrix %ux%u\n", side, side);
}

const char* applyCommand(std::string_view command) {
    StateLock lock;
    if (command.starts_with("matrix ")) {
        const auto value = command.substr(7);
        MatrixSize selected;
        if (value == "8x8" || value == "8") {
            selected = MatrixSize::Side8;
        } else if (value == "16x16" || value == "16") {
            selected = MatrixSize::Side16;
        } else {
            return "Use matrix 8x8 or matrix 16x16";
        }
        if (selected != matrixSize) {
            const auto error = saveMatrixSize(selected);
            if (error != ESP_OK) {
                return "Could not save matrix size";
            }
            matrixSize = selected;
        }
        return nullptr;
    }
    if (command.starts_with("brightness ")) {
        const auto value = command.substr(11);
        int selected = 0;
        auto result = std::from_chars(value.data(), value.data() + value.size(), selected);
        if (result.ec != std::errc{} || result.ptr != value.data() + value.size()
            || selected < 1 || selected > 255) {
            return "Brightness range: 1 to 255";
        }
        if (clockMs() - lastHubContactMs < 3500) return "Change brightness from the hub";
        if (selected != brightness) {
            const auto error = saveBrightness(static_cast<uint8_t>(selected));
            if (error != ESP_OK) return "Could not save brightness";
            brightness = selected;
        }
        return nullptr;
    }

    if (command.starts_with("palette ")) {
        const auto value = command.substr(8);
        uint32_t selected = lamp::kDefaultColor;
        if (!lamp::parseColor(value, selected)) {
            return "Unknown palette";
        }
        if (clockMs() - lastHubContactMs < 3500) return "Change palette from the hub";
        if (selected != activeColor) {
            const auto error = savePalette(selected);
            if (error != ESP_OK) return "Could not save palette";
            activeColor = selected;
        }
        playback.base.color = activeColor;
        playback.interlude.color = activeColor;
        return nullptr;
    }

    const auto now = clockMs();
    if (now - lastHubContactMs < 3500) return "Change scenes from the hub";
    uint32_t durationMs = lamp::kDefaultTimerMs;
    Effect effect;
    if (command == "timer" || command.starts_with("timer ")) {
        effect = Effect::FireTimer;
        if (command != "timer") {
            std::string_view value = command.substr(6);
            int seconds = 0;
            auto end = value.data() + value.size();
            auto result = std::from_chars(value.data(), end, seconds);
            if (result.ec != std::errc{} || result.ptr != end || seconds < 1 || seconds > kMaxTimerSeconds) {
                return "Timer range: 1 to 86400 seconds";
            }
            durationMs = seconds * 1000;
        }
    } else if (!lamp::parseEffect(command, effect)) {
        return "Unknown command";
    }
    if (effect == Effect::Countdown) durationMs = lamp::kCountdownMs;
    const auto seed = effect == Effect::Interlude ? static_cast<uint32_t>(now) : kFireSeed;
    playback.start({effect, now, durationMs, seed, activeColor});
    pendingShow.reset();
    receivedRevision = {};
    displayedRevision = {};
    return nullptr;
}

void receiveHubShow(const HubShow& show) {
    if (show.orientation >= 0 && orientation.exchange(show.orientation) != show.orientation) {
        std::printf("Orientation: rotate %u°, mirror %s\n", unsigned(show.orientation & 3) * 90,
                    show.orientation & 4 ? "on" : "off");
        saveOrientation(show.orientation);
    }
    StateLock lock;
    if (show.matrix) {
        const auto selected = show.matrix == 8 ? MatrixSize::Side8 : MatrixSize::Side16;
        if (selected != matrixSize) {
            matrixSize = selected;
            printMatrixSize(matrixSize);
            if (saveMatrixSize(matrixSize) != ESP_OK) std::puts("Could not save matrix size");
        }
    }
    lastHubContactMs = clockMs();
    if (show.revision == receivedRevision) return;
    receivedRevision = show.revision;
    pendingShow = show;
}

HubAck getHubAck() {
    StateLock lock;
    return {displayedRevision, matrixSize};
}

WebStatus getStatus() {
    StateLock lock;
    const auto now = clockMs();
    const auto visible = playback.visibleScene(now);
    return {visible.effect, matrixSize, playback.remainingMs(now), brightness, activeColor,
            estimatedLedMa.load(), framesShown.load(), uniformRgb.load(), litPixels.load(),
            wifiAlert.active(now) && visible.effect != Effect::Off};
}

void handleSerial(std::string_view command) {
    if (command == "help") {
        std::puts(kHelp);
    } else if (command == "wifi") {
        printWebPanelInfo();
    } else if (command == "matrix") {
        printMatrixSize(getStatus().matrixSize);
    } else if (command == "brightness") {
        std::printf("Brightness %u\n", unsigned(brightness));
    } else if (command == "palette") {
        char formatted[16]{};
        lamp::formatColor(activeColor, formatted);
        std::printf("Palette %s\n", formatted);
    } else if (command == "version") {
        std::printf("Lamp v3 firmware=%s\n", esp_app_get_description()->version);
        std::fflush(stdout);
    } else if (command == "status") {
        printHubStatus();
        const auto reset = esp_reset_reason();
        std::printf("Reset=%d brownout=%s LED_estimate_mA=%u LED_budget_mA=%u\n",
                    int(reset), reset == ESP_RST_BROWNOUT ? "yes" : "no", estimatedLedMa.load(), unsigned(CONFIG_LAMP_LED_MA));
    } else if (command == "frame") {
        serialFrameRequested = true;
    } else if (command.starts_with("join ")) {
        const auto error = saveHubSettings(command.substr(5));
        if (error == ESP_OK) {
            std::puts("Join saved");
            std::fflush(stdout);
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(250));
            vTaskDelay(pdMS_TO_TICKS(150));
            esp_restart();
        } else {
            std::printf("Join error (%s)\n", esp_err_to_name(error));
        }
    } else if (const auto* error = applyCommand(command)) {
        std::puts(error);
    } else {
        std::printf("OK %.*s\n", static_cast<int>(command.size()), command.data());
    }
}

void pollCommands() {
    static char line[512];
    static std::size_t length = 0;
    static bool tooLong = false;
    char input[48];
    int bytes = usb_serial_jtag_read_bytes(input, sizeof(input), 0);
    for (int i = 0; i < bytes; ++i) {
        if (input[i] == '\r' || input[i] == '\n') {
            if (tooLong) std::puts("Command too long");
            else if (length != 0) {
                handleSerial({line, length});
                std::fflush(stdout);
            }
            length = 0;
            tooLong = false;
        } else if (length < sizeof(line)) {
            line[length++] = input[i];
        } else {
            tooLong = true;
        }
    }
}

led_strip_handle_t startMatrix() {
    led_strip_config_t strip{};
    strip.strip_gpio_num = CONFIG_LAMP_DATA_GPIO;
    strip.max_leds = lamp::kMaxPixelCount;
    strip.led_model = LED_MODEL_WS2812;
    strip.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;

    led_strip_spi_config_t spi{};
    spi.clk_src = SPI_CLK_SRC_DEFAULT;
    spi.spi_bus = SPI2_HOST;
    spi.flags.with_dma = true;

    led_strip_handle_t matrix = nullptr;
    ESP_ERROR_CHECK(led_strip_new_spi_device(&strip, &spi, &matrix));
    ESP_ERROR_CHECK(led_strip_clear(matrix));
    return matrix;
}

void showFrame(led_strip_handle_t matrix, const lamp::Frame& frame, MatrixSize size, lamp::PixelScale scale) {
    const auto side = lamp::sideLength(size);
    unsigned outputSum = 0;
    uint32_t uniform = 0;
    unsigned lit = 0;
    const uint8_t turn = orientation.load();
    for (std::size_t y = 0; y < side; ++y) {
        for (std::size_t x = 0; x < side; ++x) {
            const auto pixel = scale.apply(frame[y * side + x]);
            const uint32_t rgb = (uint32_t(pixel.r) << 16) | (uint32_t(pixel.g) << 8) | pixel.b;
            if (rgb) ++lit;
            if (x == 0 && y == 0) uniform = rgb;
            else if (rgb != uniform) uniform = kMixedRgb;
            outputSum += pixel.r + pixel.g + pixel.b;
            std::size_t px = turn & 4 ? side - 1 - x : x, py = y;
            switch (turn & 3) {
                case 1: { const auto t = px; px = side - 1 - py; py = t; break; }
                case 2: px = side - 1 - px; py = side - 1 - py; break;
                case 3: { const auto t = px; px = py; py = side - 1 - t; break; }
            }
            ESP_ERROR_CHECK(led_strip_set_pixel(matrix, kLayout.ledIndex(px, py, size), pixel.r, pixel.g, pixel.b));
        }
    }
    ESP_ERROR_CHECK(led_strip_refresh(matrix));
    estimatedLedMa = (outputSum * lamp::kChannelMa + 254) / 255;
    uniformRgb = uniform;
    litPixels = lit;
    ++framesShown;
}

void reportFrame(const lamp::Frame& frame, const WebStatus& state) {
    static char pixels[lamp::kMaxPixelCount * 6 + 1];
    constexpr char hex[] = "0123456789abcdef";
    char* out = pixels;
    const unsigned side = lamp::sideLength(state.matrixSize);
    for (unsigned i = 0; i < side * side; ++i) {
        const auto pixel = frame[i];
        for (auto channel : {pixel.r, pixel.g, pixel.b}) {
            *out++ = hex[channel >> 4];
            *out++ = hex[channel & 15];
        }
    }
    *out = '\0';
    char palette[16]{};
    lamp::formatColor(state.color, palette);
    std::printf("{\"effect\":\"%s\",\"matrix\":%u,\"remainingMs\":%lu,\"brightness\":%u,\"palette\":\"%s\",\"pixels\":\"",
                lamp::effectName(state.effect), side, static_cast<unsigned long>(state.remainingMs), unsigned(state.brightness), palette);
    std::fputs(pixels, stdout);
    std::puts("\"}");
}

}  // namespace

extern "C" void app_main() {
    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();

    matrixSize = loadMatrixSize();
    loadBrightness();
    loadPalette();
    loadOrientation();
    stateMutex = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(stateMutex ? ESP_OK : ESP_ERR_NO_MEM);
    auto matrix = startMatrix();
    printMatrixSize(matrixSize);
    std::puts(kHelp);

    playback.start({Effect::Gradient, clockMs(), lamp::kDefaultTimerMs, kFireSeed, activeColor});
    static WebControl web{applyCommand, getStatus};
    auto error = startWebPanel(web);
    if (error == ESP_OK) {
        printWebPanelInfo();
        static HubControl hub{receiveHubShow, getHubAck};
        error = startHubClient(hub);
        if (error != ESP_OK) std::printf("Hub client unavailable (%s)\n", esp_err_to_name(error));
    } else {
        std::printf("Web panel unavailable (%s)\n", esp_err_to_name(error));
    }

    lamp::Frame frame{};
    auto previousSize = getStatus().matrixSize;
    int64_t nextFrameUs = esp_timer_get_time();
    for (;;) {
        pollCommands();
        int64_t nowUs = esp_timer_get_time();
        if (nowUs >= nextFrameUs) {
            Scene scene;
            MatrixSize size;
            uint64_t frameMs;
            uint32_t remainingMs = 0;
            uint8_t frameBrightness;
            HubRevision frameRevision{};
            bool showWifiAlert;
            {
                StateLock lock;
                nowUs = esp_timer_get_time();
                frameMs = kLocalClockOriginMs + nowUs / 1000;
                if (pendingShow && frameMs >= pendingShow->applyAtMs) {
                    playback = pendingShow->playback;
                    brightness = pendingShow->brightness;
                    activeColor = playback.base.color;
                    frameRevision = pendingShow->revision;
                    pendingShow.reset();
                }
                scene = playback.visibleScene(frameMs);
                wifiAlert.update(hubWifiLink(), frameMs);
                showWifiAlert = wifiAlert.active(frameMs) && scene.effect != Effect::Off;
                size = matrixSize;
                frameBrightness = brightness;
                if (serialFrameRequested) remainingMs = playback.remainingMs(frameMs);
            }
            if (previousSize == MatrixSize::Side16 && size == MatrixSize::Side8) {
                // Clear LEDs 64–255 left by the previous layout before the next 8×8 frame.
                ESP_ERROR_CHECK(led_strip_clear(matrix));
            }
            const bool pulse = scene.effect == Effect::Pulse || scene.effect == Effect::Interlude;
            if (showWifiAlert) {
                const auto scale = wifiAlert.render(frame, size, frameBrightness, frameMs, limiter);
                showFrame(matrix, frame, size, scale);
            } else if (pulse || scene.effect == Effect::Gradient || scene.effect == Effect::ColorCycle) {
                if (pulse) {
                    limiter.renderPulse(frame, size, frameBrightness, lamp::samplePulse(scene, frameMs));
                } else {
                    limiter.renderWash(frame, size, frameBrightness, scene, frameMs);
                }
                showFrame(matrix, frame, size, {lamp::kScaleUnit});
                // USB frame reports always describe the unscaled logical scene.
                if (serialFrameRequested) lamp::renderScene(scene, frameMs, size, frame);
            } else {
                lamp::renderScene(scene, frameMs, size, frame);
                const auto scale = lamp::isColorTest(scene.effect)
                    ? limiter.prepareTest(lamp::testColor(scene.color), size, frameBrightness)
                    : limiter.prepare(frame, size, CONFIG_LAMP_LED_MA && scene.effect == Effect::Off ? 0 : frameBrightness);
                showFrame(matrix, frame, size, scale);
            }
            if (serialFrameRequested) {
                serialFrameRequested = false;
                reportFrame(frame, {scene.effect, size, remainingMs, frameBrightness, scene.color});
            }
            if (frameRevision.number != 0) {
                StateLock lock;
                displayedRevision = frameRevision;
            }
            previousSize = size;
            if (!updateBootConfirmed()) checkUpdateBoot(getHubAck().revision.number != 0);
            nextFrameUs += kFrameIntervalUs;
            if (nextFrameUs <= nowUs) nextFrameUs = nowUs + kFrameIntervalUs;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
