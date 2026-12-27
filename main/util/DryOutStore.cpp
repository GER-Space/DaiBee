#include "util/DryOutStore.h"

#include "esp_log.h"
#include "nvs.h"

namespace daibee::DryOutStore {

static const char *TAG = "DryOutStore";

static constexpr const char *kNamespace  = "daibee";
static constexpr const char *kKeyEnabled = "dry_en";  // u8
static constexpr const char *kKeyMinutes = "dry_min"; // u16
static constexpr const char *kKeyActive  = "dry_act"; // blob, see Blob

// Fixed layout, independent of enum sizes and padding.
struct __attribute__((packed)) Blob {
    uint8_t  version;
    uint8_t  mode;
    uint8_t  fan;
    int16_t  setpoint;
    uint16_t remainingMin;
};
static constexpr uint8_t kBlobVersion = 1;

DryOutSettings loadSettings()
{
    DryOutSettings s;
    nvs_handle_t   h;
    if (nvs_open(kNamespace, NVS_READONLY, &h) == ESP_OK) {
        uint8_t  en  = 0;
        uint16_t min = 0;
        if (nvs_get_u8(h, kKeyEnabled, &en) == ESP_OK) s.enabled = en != 0;
        if (nvs_get_u16(h, kKeyMinutes, &min) == ESP_OK && validDryOutMinutes(min)) s.minutes = min;
        nvs_close(h);
    }
    ESP_LOGI(TAG, "dry-out %s, %u min", s.enabled ? "on" : "off", s.minutes);
    return s;
}

void saveSettings(const DryOutSettings &s)
{
    nvs_handle_t h;
    esp_err_t    err = nvs_open(kNamespace, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, kKeyEnabled, s.enabled ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_u16(h, kKeyMinutes, s.minutes);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "saving settings failed: %s", esp_err_to_name(err));
    }
}

std::optional<DryOutSaved> loadActive()
{
    nvs_handle_t h;
    if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) {
        return std::nullopt;
    }
    Blob   b{};
    size_t len = sizeof(b);
    esp_err_t err = nvs_get_blob(h, kKeyActive, &b, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(b) || b.version != kBlobVersion ||
        b.mode > static_cast<uint8_t>(AcMode::Fan) || b.fan > static_cast<uint8_t>(AcFan::Speed5)) {
        return std::nullopt;
    }
    DryOutSaved s;
    s.mode         = static_cast<AcMode>(b.mode);
    s.fan          = static_cast<AcFan>(b.fan);
    s.setpoint     = clampSetpoint(b.setpoint);
    s.remainingMin = b.remainingMin > kDryOutMaxMinutes ? kDryOutMaxMinutes : b.remainingMin;
    return s;
}

void saveActive(const std::optional<DryOutSaved> &saved)
{
    nvs_handle_t h;
    esp_err_t    err = nvs_open(kNamespace, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (saved) {
            const Blob b{kBlobVersion, static_cast<uint8_t>(saved->mode), static_cast<uint8_t>(saved->fan),
                         saved->setpoint, saved->remainingMin};
            err = nvs_set_blob(h, kKeyActive, &b, sizeof(b));
        } else {
            err = nvs_erase_key(h, kKeyActive);
            if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "saving dry-out state failed: %s", esp_err_to_name(err));
    }
}

} // namespace daibee::DryOutStore
