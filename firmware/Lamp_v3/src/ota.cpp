#include "ota.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstring>

#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"

extern const char trustKey[] asm("_binary_release_public_pem_start");

namespace {
std::atomic<bool> confirmed{false};
char lastAttempt[17]{};
const char* transfer = "idle";  // Written and read only by the sync task.

uint32_t versionNumber(const char* value) {
    uint32_t version = 0;
    const auto length = strnlen(value, 32);
    if (!length || length == 32 || value[0] == '0') return 0;
    auto parsed = std::from_chars(value, value + length, version);
    return parsed.ec == std::errc{} && parsed.ptr == value + length ? version : 0;
}

int unhex(const char* text, unsigned char* out, size_t capacity) {
    const size_t n = text ? strlen(text) : 0;
    if (!n || n % 2 || n / 2 > capacity) return 0;
    for (size_t i = 0; i < n; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
        unsigned v = c <= '9' ? c - '0' : c - 'a' + 10;
        if (i % 2) out[i/2] |= v; else out[i/2] = v << 4;
    }
    return n / 2;
}

bool signedDigest(const unsigned char* digest, const char* signature) {
    unsigned char sig[72];
    int length = unhex(signature, sig, sizeof(sig));
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    bool ok = length && mbedtls_pk_parse_public_key(&key, reinterpret_cast<const unsigned char*>(trustKey),
                                                    strlen(trustKey) + 1) == 0
           && mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, digest, 32, sig, length) == 0;
    mbedtls_pk_free(&key);
    return ok;
}

bool install(const char* url, const char* bearer, const char* lampId, const esp_partition_t* dest,
             size_t size, uint32_t version, const unsigned char expected[32]) {
    esp_http_client_config_t config{};
    config.url = url;
    config.timeout_ms = 5000;
    config.disable_auto_redirect = true;
    auto client = esp_http_client_init(&config);
    if (!client) return false;
    esp_http_client_set_header(client, "Authorization", bearer);
    esp_http_client_set_header(client, "X-Lamp-Id", lampId);

    esp_ota_handle_t ota = 0;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    bool ok = esp_http_client_open(client, 0) == ESP_OK && esp_http_client_fetch_headers(client) == int64_t(size)
           && esp_http_client_get_status_code(client) == 200 && mbedtls_sha256_starts(&sha, 0) == 0
           && esp_ota_begin(dest, size, &ota) == ESP_OK;
    static unsigned char block[2048];
    const int64_t deadline = esp_timer_get_time() + 90'000'000;
    size_t read = 0;
    while (ok && read < size) {
        const int n = esp_http_client_read(client, reinterpret_cast<char*>(block), std::min(sizeof(block), size - read));
        ok = n > 0 && esp_timer_get_time() < deadline && mbedtls_sha256_update(&sha, block, n) == 0
          && esp_ota_write(ota, block, n) == ESP_OK;
        if (ok) read += n;
    }
    unsigned char actual[32];
    ok = ok && read == size && mbedtls_sha256_finish(&sha, actual) == 0 && memcmp(expected, actual, 32) == 0;
    mbedtls_sha256_free(&sha);
    esp_http_client_cleanup(client);
    if (!ok) {
        if (ota) esp_ota_abort(ota);
        return false;
    }
    esp_app_desc_t desc{};
    return esp_ota_end(ota) == ESP_OK && esp_ota_get_partition_description(dest, &desc) == ESP_OK
        && strncmp(desc.project_name, esp_app_get_description()->project_name, sizeof(desc.project_name)) == 0
        && versionNumber(desc.version) == version && esp_ota_set_boot_partition(dest) == ESP_OK;
}
}  // namespace

void considerUpdate(const cJSON* offer, const char* syncUrl, const char* bearer, const char* lampId) {
    if (!cJSON_IsObject(offer) || !confirmed.load()) return;
    auto field = [offer](const char* key) { return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(offer, key)); };
    const char* id = field("id");
    if (!id || strlen(id) != 16 || strspn(id, "0123456789abcdef") != 16 || strcmp(id, lastAttempt) == 0) return;
    strcpy(lastAttempt, id);
    transfer = "rejected";
    const auto version = field("version");
    const auto number = version ? versionNumber(version) : 0;
    const auto size = cJSON_GetObjectItemCaseSensitive(offer, "size");
    const auto dest = esp_ota_get_next_update_partition(nullptr);
    unsigned char digest[32];
    if (!dest || !cJSON_IsNumber(size) || size->valueint <= 0 || size->valuedouble != size->valueint
        || uint32_t(size->valueint) > dest->size || number <= versionNumber(esp_app_get_description()->version)
        || unhex(field("hash"), digest, sizeof(digest)) != 32 || !signedDigest(digest, field("signature"))) return;
    const auto suffix = strstr(syncUrl, "/api/lamp/sync");
    if (!suffix) return;
    char url[96];
    snprintf(url, sizeof(url), "%.*s/api/lamp/update/%s", int(suffix - syncUrl), syncUrl, id);
    transfer = "failed";
    if (install(url, bearer, lampId, dest, size->valueint, number, digest)) esp_restart();
}

const char* updateAttempt() { return lastAttempt; }
const char* updateStatus() { return transfer; }
bool updateBootConfirmed() { return confirmed.load(); }

void checkUpdateBoot(bool displayedHubFrame) {
    if (confirmed.load()) return;
    const auto now = esp_timer_get_time();
    static int64_t nextCheck = 0;
    if (now < nextCheck) return;
    nextCheck = now + 500'000;
    esp_ota_img_states_t state;
    auto err = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state);
    if (err == ESP_ERR_NOT_FOUND || (err == ESP_OK && state != ESP_OTA_IMG_PENDING_VERIFY)) {
        confirmed = true;
    } else if (err == ESP_OK && displayedHubFrame) {
        confirmed = esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
    } else if (now > 90'000'000 && err == ESP_OK) {
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}
