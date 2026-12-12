#include "web.h"

#include "hub.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "bootloader_random.h"
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

extern const char panel_html_start[] asm("_binary_panel_html_start");

namespace {

constexpr char kTag[] = "lamp_web";
char ssid[32]{};
char password[17]{};
bool ready = false;

esp_err_t loadPassword() {
    nvs_handle_t handle;
    ESP_RETURN_ON_ERROR(nvs_open("lamp", NVS_READWRITE, &handle), kTag, "open settings");
    size_t length = sizeof(password);
    auto error = nvs_get_str(handle, "ap_password", password, &length);
    if (error == ESP_ERR_NVS_NOT_FOUND) {
        uint32_t random[2];
        bootloader_random_enable();
        esp_fill_random(random, sizeof(random));
        bootloader_random_disable();
        std::snprintf(password, sizeof(password), "%08" PRIx32 "%08" PRIx32, random[0], random[1]);
        error = nvs_set_str(handle, "ap_password", password);
        if (error == ESP_OK) error = nvs_commit(handle);
    } else if (error == ESP_OK && length != sizeof(password)) {
        error = ESP_ERR_INVALID_SIZE;
    }
    nvs_close(handle);
    return error;
}

esp_err_t sendPanel(httpd_req_t* request) {
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    return httpd_resp_sendstr(request, panel_html_start);
}

esp_err_t sendStatus(httpd_req_t* request) {
    auto state = static_cast<WebControl*>(request->user_ctx)->status();
    char palette[16]{};
    lamp::formatColor(state.color, palette);
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), kTag, "read MAC");
    const auto reset = esp_reset_reason();
    const auto uptime = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
    char rgb[16] = "null";
    if (state.uniformRgb != kMixedRgb) {
        std::snprintf(rgb, sizeof(rgb), "[%u,%u,%u]", unsigned(state.uniformRgb >> 16),
                      unsigned((state.uniformRgb >> 8) & 255), unsigned(state.uniformRgb & 255));
    }
    const auto link = hubWifiLink();
    const char* wifi = link == lamp::WifiLink::Standalone ? "standalone"
        : link == lamp::WifiLink::Connected ? "connected" : "offline";
    char json[544];
    std::snprintf(json, sizeof(json),
                  "{\"lamp\":true,\"id\":\"%02x%02x%02x%02x%02x%02x\",\"firmware\":\"%s\","
                  "\"effect\":\"%s\",\"matrix\":%u,\"remainingMs\":%" PRIu32 ",\"brightness\":%u,\"palette\":\"%s\","
                  "\"uptimeSec\":%" PRIu32 ",\"framesShown\":%" PRIu32 ",\"resetReason\":%d,\"brownout\":%s,"
                  "\"ledEstimateMa\":%u,\"ledBudgetMa\":%u,\"uniformRgb\":%s,\"litPixels\":%u,\"wifi\":\"%s\",\"wifiAlert\":%s}",
                  unsigned(mac[0]), unsigned(mac[1]), unsigned(mac[2]), unsigned(mac[3]), unsigned(mac[4]), unsigned(mac[5]),
                  esp_app_get_description()->version, effectName(state.effect), lamp::sideLength(state.matrixSize), state.remainingMs,
                  unsigned(state.brightness), palette, uptime, state.framesShown, int(reset),
                  reset == ESP_RST_BROWNOUT ? "true" : "false", state.ledEstimateMa, unsigned(CONFIG_LAMP_LED_MA), rgb, state.litPixels,
                  wifi, state.wifiAlert ? "true" : "false");
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_sendstr(request, json);
}

esp_err_t receiveCommand(httpd_req_t* request) {
    // A cross-origin browser request cannot add the panel header without CORS approval.
    char marker[2];
    if (httpd_req_get_hdr_value_str(request, "X-Lamp-Panel", marker, sizeof(marker)) != ESP_OK
        || marker[0] != '1') {
        httpd_resp_set_status(request, "403 Forbidden");
        return httpd_resp_sendstr(request, "Use the lamp panel");
    }
    char command[48];
    const auto length = request->content_len;
    if (length == 0 || length > sizeof(command)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid command length");
    }
    for (size_t read = 0; read < length;) {
        int bytes = httpd_req_recv(request, command + read, length - read);
        if (bytes <= 0) return ESP_FAIL;
        read += bytes;
    }
    auto error = static_cast<WebControl*>(request->user_ctx)->command({command, length});
    if (error) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, error);
    return sendStatus(request);
}

esp_err_t receiveJoin(httpd_req_t* request) {
    char password[65];
    if (httpd_req_get_hdr_value_str(request, "X-Lamp-Wifi-Key", password, sizeof(password)) != ESP_OK
        || !password[0]) {
        httpd_resp_set_status(request, "403 Forbidden");
        return httpd_resp_sendstr(request, "Wi-Fi key required");
    }
    char json[512];
    const size_t length = request->content_len;
    if (length == 0 || length > sizeof(json)) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid settings length");
    for (size_t read = 0; read < length;) {
        int bytes = httpd_req_recv(request, json + read, length - read);
        if (bytes <= 0) return ESP_FAIL;
        read += bytes;
    }
    const auto error = joinHubFromNetwork({json, length}, password);
    if (error == ESP_ERR_NOT_ALLOWED) {
        httpd_resp_set_status(request, "403 Forbidden");
        return httpd_resp_sendstr(request, "Wrong Wi-Fi key");
    }
    if (error != ESP_OK) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid hub settings");
    const auto response = httpd_resp_sendstr(request, "Joined");
    vTaskDelay(pdMS_TO_TICKS(250));
    esp_restart();
    return response;
}

}  // namespace

esp_err_t startWebPanel(WebControl& control) {
    ESP_RETURN_ON_ERROR(loadPassword(), kTag, "Wi-Fi password");
    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP), kTag, "read MAC");
    std::snprintf(ssid, sizeof(ssid), "Lamp-v3-%02X%02X", unsigned(mac[4]), unsigned(mac[5]));
    ESP_RETURN_ON_ERROR(esp_netif_init(), kTag, "network stack");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), kTag, "event loop");
    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&config), kTag, "Wi-Fi init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), kTag, "Wi-Fi storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), kTag, "Wi-Fi mode");
    wifi_config_t wifi{};
    std::memcpy(wifi.ap.ssid, ssid, std::strlen(ssid));
    wifi.ap.ssid_len = std::strlen(ssid);
    std::memcpy(wifi.ap.password, password, sizeof(password));
    wifi.ap.channel = 1;
    wifi.ap.max_connection = 2;
    wifi.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wifi.ap.pmf_cfg.capable = true;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wifi), kTag, "AP settings");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), kTag, "AP start");

    httpd_config_t http = HTTPD_DEFAULT_CONFIG();
    http.lru_purge_enable = true;
    http.recv_wait_timeout = 2;
    httpd_handle_t server = nullptr;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &http), kTag, "HTTP server");
    const httpd_uri_t routes[]{
        {.uri = "/", .method = HTTP_GET, .handler = sendPanel, .user_ctx = &control},
        {.uri = "/api/status", .method = HTTP_GET, .handler = sendStatus, .user_ctx = &control},
        {.uri = "/api/command", .method = HTTP_POST, .handler = receiveCommand, .user_ctx = &control},
        {.uri = "/api/join", .method = HTTP_POST, .handler = receiveJoin, .user_ctx = &control},
    };
    for (const auto& route : routes) {
        auto error = httpd_register_uri_handler(server, &route);
        if (error != ESP_OK) {
            httpd_stop(server);
            return error;
        }
    }
    ready = true;
    return ESP_OK;
}

void printWebPanelInfo() {
    if (!ready) {
        std::puts("Web panel unavailable");
        return;
    }
    std::printf("Wi-Fi %s\nPassword %s\nOpen http://192.168.4.1/\n", ssid, password);
}
