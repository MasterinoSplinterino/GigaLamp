#include "hub.h"
#include "ota.h"
#include "esp_app_desc.h"

#include <atomic>
#include <cstddef>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "mdns.h"
#include "nvs.h"

uint64_t clockMs() {
    return kLocalClockOriginMs + esp_timer_get_time() / 1000;
}

namespace {

constexpr char kTag[] = "lamp_hub";
constexpr char kConfigKey[] = "hub_config";
struct Settings {
    char ssid[33];
    char password[65];
    char host[16];
    char token[33];
    uint16_t port;
    char localHost[70];
};

struct Response {
    char data[1024];
    size_t size;
};

Settings settings{};
std::atomic<bool> stationEnabled{false};
std::atomic<bool> connected{false};
std::atomic<bool> hubOnline{false};
std::atomic<unsigned> disconnectReason{0};

const char* jsonString(const cJSON* object, const char* key) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, key));
}

bool jsonNumber(const cJSON* object, const char* key, uint64_t limit, uint64_t& result) {
    const auto* item = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > limit) return false;
    result = static_cast<uint64_t>(item->valuedouble);
    return result == item->valuedouble;
}

template <size_t N>
bool copyField(char (&target)[N], const char* source) {
    if (!source || std::strlen(source) >= N) return false;
    std::strcpy(target, source);
    return true;
}

esp_err_t loadPresetSettings() {
    if (CONFIG_LAMP_WIFI_SSID[0] == '\0') return ESP_ERR_NOT_FOUND;
    Settings candidate{};
    in_addr address{};
    const bool valid = copyField(candidate.ssid, CONFIG_LAMP_WIFI_SSID)
        && copyField(candidate.password, CONFIG_LAMP_WIFI_PASSWORD)
        && copyField(candidate.host, CONFIG_LAMP_HUB_HOST)
        && (candidate.host[0] == '\0' || inet_pton(AF_INET, candidate.host, &address) == 1)
        && copyField(candidate.token, CONFIG_LAMP_HUB_TOKEN) && std::strlen(candidate.token) == 32;
    const char* localHost = CONFIG_LAMP_HUB_LOCAL_HOST;
    const bool hostValid = localHost[0] == '\0' || (copyField(candidate.localHost, localHost)
        && std::string_view(localHost).ends_with(".local")
        && std::strspn(localHost, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") == std::strlen(localHost));
    if (!valid || !hostValid) {
        ESP_LOGE(kTag, "Invalid preconfigured network settings");
        return ESP_ERR_INVALID_ARG;
    }
    candidate.port = CONFIG_LAMP_HUB_PORT;
    settings = candidate;
    return ESP_OK;
}

esp_err_t loadSettings() {
    nvs_handle_t handle;
    auto error = nvs_open("lamp", NVS_READONLY, &handle);
    if (error == ESP_OK) {
        size_t size = sizeof(settings);
        error = nvs_get_blob(handle, kConfigKey, &settings, &size);
        nvs_close(handle);
        if (error == ESP_OK) {
            if (size != sizeof(settings) && size != offsetof(Settings, localHost)) return ESP_ERR_INVALID_SIZE;
            return ESP_OK;
        }
        if (error != ESP_ERR_NVS_NOT_FOUND) return error;
    } else if (error != ESP_ERR_NVS_NOT_FOUND) {
        return error;
    }
    return loadPresetSettings();
}

bool parseScene(const cJSON* json, int64_t offset, lamp::Scene& scene) {
    const char* name = jsonString(json, "effect");
    uint64_t start, duration, seed;
    if (!name || !jsonNumber(json, "startMs", kLocalClockOriginMs / 2, start)
        || !jsonNumber(json, "durationMs", 86'400'000, duration)
        || !jsonNumber(json, "seed", UINT32_MAX, seed)) return false;
    const auto localStart = static_cast<int64_t>(start) + offset;
    if (localStart < 0) return false;
    if (!lamp::parseEffect(name, scene.effect)) return false;
    scene.color = lamp::kDefaultColor;
    if (const char* color = jsonString(json, "color")) {
        if (!lamp::parseColor(color, scene.color)) return false;
    }
    scene.startMs = static_cast<uint64_t>(localStart);
    scene.durationMs = static_cast<uint32_t>(duration);
    scene.seed = static_cast<uint32_t>(seed);
    uint64_t interludeSeed = 0;
    if (cJSON_GetObjectItemCaseSensitive(json, "interludeSeed")
        && !jsonNumber(json, "interludeSeed", UINT32_MAX, interludeSeed)) return false;
    scene.interludeSeed = static_cast<uint32_t>(interludeSeed);
    return true;
}

bool parseShow(const cJSON* root, uint64_t sampleTime, HubShow& show) {
    uint64_t epochTime, revision, applyAt, brightness;
    const auto* epoch = jsonString(root, "epoch");
    bool ok = epoch && std::strlen(epoch) == 12
           && jsonNumber(root, "hubNowMs", kLocalClockOriginMs / 2, epochTime)
           && jsonNumber(root, "revision", UINT32_MAX, revision)
           && jsonNumber(root, "applyAtMs", kLocalClockOriginMs / 2, applyAt)
           && jsonNumber(root, "brightness", 255, brightness) && brightness > 0;
    if (ok) {
        const auto offset = static_cast<int64_t>(sampleTime) - static_cast<int64_t>(epochTime);
        const auto localApply = offset + static_cast<int64_t>(applyAt);
        std::memcpy(show.revision.epoch.data(), epoch, show.revision.epoch.size());
        show.revision.number = revision;
        show.brightness = brightness;
        const auto* extra = cJSON_GetObjectItemCaseSensitive(root, "interlude");
        ok = localApply >= 0
          && parseScene(cJSON_GetObjectItemCaseSensitive(root, "base"), offset, show.playback.base)
          && (cJSON_IsNull(extra) || parseScene(extra, offset, show.playback.interlude));
        if (ok) show.applyAtMs = localApply;
        uint64_t orientation;
        if (ok && jsonNumber(root, "orientation", 7, orientation)) show.orientation = static_cast<int8_t>(orientation);
        uint64_t side;
        if (ok && jsonNumber(root, "matrix", 16, side) && (side == 8 || side == 16)) show.matrix = side;
    }
    return ok;
}

void onNetworkEvent(void*, esp_event_base_t event, int32_t id, void* data) {
    if (event == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto* info = static_cast<ip_event_got_ip_t*>(data);
        ESP_LOGI(kTag, "Wi-Fi connected " IPSTR, IP2STR(&info->ip_info.ip));
        connected = true;
        disconnectReason = 0;
    } else if (event == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        auto* info = static_cast<wifi_event_sta_disconnected_t*>(data);
        ESP_LOGI(kTag, "Wi-Fi disconnected (%u)", unsigned(info->reason));
        connected = false;
        hubOnline = false;
        disconnectReason = info->reason;
    }
}

esp_err_t onResponse(esp_http_client_event_t* event) {
    if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    auto& response = *static_cast<Response*>(event->user_data);
    if (event->data_len < 0 || static_cast<size_t>(event->data_len) > sizeof(response.data) - response.size) {
        response.size = sizeof(response.data);
        return ESP_FAIL;
    }
    std::memcpy(response.data + response.size, event->data, event->data_len);
    response.size += event->data_len;
    return ESP_OK;
}

bool resolveHostname(const char* hostname, char* address, size_t addressSize) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(hostname, nullptr, &hints, &result) != 0) return false;
    auto* addr = reinterpret_cast<sockaddr_in*>(result->ai_addr);
    const bool ok = inet_ntop(AF_INET, &addr->sin_addr, address, addressSize) != nullptr;
    freeaddrinfo(result);
    return ok;
}

bool discoverHub(char* address, size_t addressSize, uint16_t& port) {
    mdns_result_t* results = nullptr;
    const auto error = mdns_query_ptr("_lamp-v3", "_tcp", 1500, 1, &results);
    if (error != ESP_OK || !results) {
        if (results) mdns_query_results_free(results);
        return false;
    }
    mdns_result_t* service = nullptr;
    if ((!results->hostname || !results->port) && results->instance_name) {
        mdns_query_srv(results->instance_name, "_lamp-v3", "_tcp", 1500, &service);
    }
    const char* hostname = results->hostname ? results->hostname : (service ? service->hostname : nullptr);
    const uint16_t discoveredPort = results->port ? results->port : (service ? service->port : 0);
    esp_ip4_addr_t ip{};
    const bool ok = hostname && discoveredPort && mdns_query_a(hostname, 1500, &ip) == ESP_OK
        && inet_ntop(AF_INET, &ip, address, addressSize) != nullptr;
    if (service) mdns_query_results_free(service);
    mdns_query_results_free(results);
    if (ok) {
        port = discoveredPort;
        ESP_LOGI(kTag, "Hub discovered at %s:%u", address, unsigned(port));
    }
    return ok;
}

void adoptHubToken(const cJSON* root, char* authorization, size_t authorizationSize) {
    const char* token = jsonString(root, "hubToken");
    if (!token || std::strlen(token) != 32 || std::strcmp(token, settings.token) == 0) return;
    char previous[sizeof(settings.token)];
    std::strcpy(previous, settings.token);
    std::strcpy(settings.token, token);
    nvs_handle_t handle;
    auto error = nvs_open("lamp", NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        error = nvs_set_blob(handle, kConfigKey, &settings, sizeof(settings));
        if (error == ESP_OK) error = nvs_commit(handle);
        nvs_close(handle);
    }
    if (error == ESP_OK) {
        std::snprintf(authorization, authorizationSize, "Bearer %s", settings.token);
    } else {
        std::strcpy(settings.token, previous);
        ESP_LOGE(kTag, "Could not save renewed hub token (%s)", esp_err_to_name(error));
    }
}

void runClient(void* argument) {
    auto& control = *static_cast<HubControl*>(argument);
    char url[64]{}, authorization[48], id[13];
    char resolvedAddress[INET_ADDRSTRLEN]{};
    uint16_t resolvedPort = settings.port;
    uint8_t mac[6]{};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    std::snprintf(id, sizeof(id), "%02x%02x%02x%02x%02x%02x",
                  unsigned(mac[0]), unsigned(mac[1]), unsigned(mac[2]), unsigned(mac[3]), unsigned(mac[4]), unsigned(mac[5]));
    std::snprintf(authorization, sizeof(authorization), "Bearer %s", settings.token);
    Response response{};
    esp_http_client_config_t config{};
    config.url = "http://127.0.0.1/";
    config.event_handler = onResponse;
    config.user_data = &response;
    config.timeout_ms = 900;
    config.keep_alive_enable = true;
    config.disable_auto_redirect = true;
    auto client = esp_http_client_init(&config);
    if (!client) {
        vTaskDelete(nullptr);
        return;
    }
    esp_http_client_set_header(client, "Authorization", authorization);
    esp_http_client_set_header(client, "X-Lamp-Id", id);

    esp_http_client_set_header(client, "X-Lamp-Firmware", esp_app_get_description()->version);
    bool resolveHost = true;
    bool renewToken = false;
    for (;;) {
        if (!connected) {
            esp_http_client_close(client);
            resolveHost = true;
            esp_wifi_connect();
            for (int i = 0; i < 30 && !connected; ++i) vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (resolveHost) {
            bool resolved = settings.localHost[0]
                && resolveHostname(settings.localHost, resolvedAddress, sizeof(resolvedAddress));
            if (!resolved && settings.host[0]) {
                copyField(resolvedAddress, settings.host);
                resolvedPort = settings.port;
                resolved = true;
            }
            if (!resolved && !settings.host[0]) {
                resolved = discoverHub(resolvedAddress, sizeof(resolvedAddress), resolvedPort);
            }
            if (!resolved && resolvedAddress[0]) resolved = true;
            if (!resolved) {
                if (hubOnline.exchange(false)) ESP_LOGI(kTag, "Hub unavailable");
                vTaskDelay(pdMS_TO_TICKS(300));
                continue;
            }
            std::snprintf(url, sizeof(url), "http://%s:%u/api/lamp/sync", resolvedAddress, unsigned(resolvedPort));
            esp_http_client_set_url(client, url);
        }
        const auto ack = control.ack();
        char acknowledged[30], side[3];
        std::snprintf(acknowledged, sizeof(acknowledged), "%s/%" PRIu32, ack.revision.epoch.data(), ack.revision.number);
        std::snprintf(side, sizeof(side), "%u", lamp::sideLength(ack.size));
        esp_http_client_set_header(client, "X-Lamp-Ack", acknowledged);
        esp_http_client_set_header(client, "X-Lamp-Matrix", side);

        esp_http_client_set_header(client, "X-Lamp-Confirmed", updateBootConfirmed() ? "1" : "0");
        esp_http_client_set_header(client, "X-Lamp-Update", updateStatus());
        esp_http_client_set_header(client, "X-Lamp-Attempt", updateAttempt());
        esp_http_client_set_header(client, "X-Lamp-Wifi-Key", renewToken ? settings.password : "");
        response.size = 0;
        const auto before = clockMs();
        const auto result = esp_http_client_perform(client);
        const auto after = clockMs();
        HubShow show{};
        auto* root = response.size < sizeof(response.data) ? cJSON_ParseWithLength(response.data, response.size) : nullptr;
        const auto statusCode = esp_http_client_get_status_code(client);
        if (statusCode == 401) renewToken = true;
        else if (statusCode == 200) renewToken = false;
        const bool ok = connected && result == ESP_OK && statusCode == 200
            && root && parseShow(root, before + (after - before) / 2, show);
        if (ok) {
            adoptHubToken(root, authorization, sizeof(authorization));
            esp_http_client_set_header(client, "Authorization", authorization);
            control.receive(show);
            considerUpdate(cJSON_GetObjectItemCaseSensitive(root, "update"), url, authorization, id);
        }
        cJSON_Delete(root);
        resolveHost = !ok;
        if (ok != hubOnline.exchange(ok)) {
            ESP_LOGI(kTag, "Hub %s", ok ? "connected" : "unavailable");
        }
        vTaskDelay(pdMS_TO_TICKS(ok ? 55 : 300));
    }
}

}  // namespace

esp_err_t saveHubSettings(std::string_view json) {
    auto* root = cJSON_ParseWithLength(json.data(), json.size());
    Settings candidate{};
    uint64_t port;
    in_addr address{};
    const bool valid = copyField(candidate.ssid, jsonString(root, "ssid")) && candidate.ssid[0]
        && copyField(candidate.password, jsonString(root, "password"))
        && copyField(candidate.host, jsonString(root, "host"))
        && inet_pton(AF_INET, candidate.host, &address) == 1
        && copyField(candidate.token, jsonString(root, "token")) && std::strlen(candidate.token) == 32
        && jsonNumber(root, "port", 65535, port) && port > 0;
    const auto* localHost = jsonString(root, "localHost");
    const bool hostValid = !localHost || (copyField(candidate.localHost, localHost)
        && std::string_view(localHost).ends_with(".local")
        && std::strspn(localHost, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.") == std::strlen(localHost));
    cJSON_Delete(root);
    if (!valid || !hostValid) return ESP_ERR_INVALID_ARG;
    candidate.port = port;
    nvs_handle_t handle;
    auto error = nvs_open("lamp", NVS_READWRITE, &handle);
    if (error != ESP_OK) return error;
    error = nvs_set_blob(handle, kConfigKey, &candidate, sizeof(candidate));
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
    return error;
}

esp_err_t joinHubFromNetwork(std::string_view json, std::string_view wifiPassword) {
    if (wifiPassword != settings.password) return ESP_ERR_NOT_ALLOWED;
    return saveHubSettings(json);
}

esp_err_t startHubClient(HubControl& control) {
    auto error = loadSettings();
    if (error == ESP_ERR_NOT_FOUND) return ESP_OK;
    if (error != ESP_OK) return error;
    if (!settings.host[0]) ESP_RETURN_ON_ERROR(mdns_init(), kTag, "mDNS init");

    wifi_config_t wifi{};
    std::memcpy(wifi.sta.ssid, settings.ssid, sizeof(wifi.sta.ssid));
    std::memcpy(wifi.sta.password, settings.password, sizeof(wifi.sta.password));
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi), kTag, "station settings");
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), kTag, "station power save");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, onNetworkEvent, nullptr), kTag, "disconnect handler");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onNetworkEvent, nullptr), kTag, "station IP handler");
    if (xTaskCreate(runClient, "lamp_hub", 12288, &control, 4, nullptr) != pdPASS) return ESP_ERR_NO_MEM;
    stationEnabled = true;
    return ESP_OK;
}

lamp::WifiLink hubWifiLink() {
    if (!stationEnabled) return lamp::WifiLink::Standalone;
    return connected ? lamp::WifiLink::Connected : lamp::WifiLink::Offline;
}

void printHubStatus() {
    std::printf("Hub configured=%s wifi=%s hub=%s disconnect_reason=%u\n",
                settings.port ? "yes" : "no", connected.load() ? "connected" : "offline",
                hubOnline.load() ? "connected" : "offline", disconnectReason.load());
}
