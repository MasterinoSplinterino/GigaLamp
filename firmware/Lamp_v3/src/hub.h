#pragma once

#include "scenes.h"
#include "wifi_alert.h"

#include <array>
#include <string_view>

#include "esp_err.h"

constexpr uint64_t kLocalClockOriginMs = uint64_t{1} << 40;
uint64_t clockMs();

struct HubRevision {
    std::array<char, 13> epoch{};
    uint32_t number = 0;
    bool operator==(const HubRevision&) const = default;
};

struct HubShow {
    HubRevision revision;
    lamp::Playback playback;
    uint64_t applyAtMs;
    uint8_t brightness = 64;
    int8_t orientation = -1;
    uint8_t matrix = 0;  // 8 or 16 from the hub; 0 = not sent  // bits 0-1: rotation ×90°, bit 2: mirror; -1 = not sent
};

struct HubAck {
    HubRevision revision;
    lamp::MatrixSize size;
};

struct HubControl {
    void (*receive)(const HubShow&);
    HubAck (*ack)();
};

esp_err_t saveHubSettings(std::string_view json);
esp_err_t joinHubFromNetwork(std::string_view json, std::string_view wifiPassword);
esp_err_t startHubClient(HubControl& control);
lamp::WifiLink hubWifiLink();
void printHubStatus();
