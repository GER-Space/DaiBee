#include "util/DryOutStore.h"

#include "esp_log.h"
#include "nvs.h"

namespace daibee::DryOutStore {

static const char *TAG = "DryOutStore";

static constexpr const char *kNamespace  = "daibee";
static constexpr const char *kKeyEnabled = "dry_en";  // u8
static constexpr const char *kKeyMinutes = "dry_min"; // u16
static constexpr const char *kKeySmart   = "dry_smt"; // u8
static constexpr const char *kKeyActive  = "dry_act"; // blob, see Blob
static constexpr const char *kKeyClean   = "sc_act";  // blob, see CleanBlob

// Fixed layout, independent of enum sizes and padding.
// Version 1 (firmware 0.4.x) had no driedMin; it is still read, with driedMin = 0
// (the smart minimum then counts from the restart, the remaining time is kept).
struct __attribute__((packed)) BlobV1 {
    uint8_t  version;
    uint8_t  mode;
    uint8_t  fan;
    int16_t  setpoint;
    uint16_t remainingMin;
};
struct __attribute__((packed)) Blob {
    uint8_t  version;
    uint8_t  mode;
    uint8_t  fan;
    int16_t  setpoint;
    uint16_t remainingMin;
    uint16_t driedMin;
};
static constexpr uint8_t kBlobVersion = 2;

struct __attribute__((packed)) CleanBlob {
    uint8_t  version;
    uint8_t  drying; // 0 cold phase, 1 dry phase
    uint8_t  mode;
    uint8_t  fan;
    int16_t  setpoint;
    uint16_t remainingMin;
    uint16_t driedMin;
};
static constexpr uint8_t kCleanBlobVersion = 1;

static bool validModeFan(uint8_t mode, uint8_t fan)
{
    return mode <= static_cast<uint8_t>(AcMode::Fan) && fan <= static_cast<uint8_t>(AcFan::Speed5);
}

static uint16_t clampMinutes(uint16_t m) { return m > kDryOutMaxMinutes ? kDryOutMaxMinutes : m; }

DryOutSettings loadSettings()
{
    DryOutSettings s;
    nvs_handle_t   h;
    if (nvs_open(kNamespace, NVS_READONLY, &h) == ESP_OK) {
        uint8_t  en  = 0;
        uint8_t  smt = 0;
        uint16_t min = 0;
        if (nvs_get_u8(h, kKeyEnabled, &en) == ESP_OK) s.enabled = en != 0;
        if (nvs_get_u16(h, kKeyMinutes, &min) == ESP_OK && validDryOutMinutes(min)) s.minutes = min;
        if (nvs_get_u8(h, kKeySmart, &smt) == ESP_OK) s.smart = smt != 0;
        nvs_close(h);
    }
    ESP_LOGI(TAG, "dry-out %s, %u min, smart %s", s.enabled ? "on" : "off", s.minutes, s.smart ? "on" : "off");
    return s;
}

void saveSettings(const DryOutSettings &s)
{
    nvs_handle_t h;
    esp_err_t    err = nvs_open(kNamespace, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, kKeyEnabled, s.enabled ? 1 : 0);
        if (err == ESP_OK) err = nvs_set_u16(h, kKeyMinutes, s.minutes);
        if (err == ESP_OK) err = nvs_set_u8(h, kKeySmart, s.smart ? 1 : 0);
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
    Blob      b{};
    size_t    len = sizeof(b);
    esp_err_t err = nvs_get_blob(h, kKeyActive, &b, &len);
    nvs_close(h);
    if (err != ESP_OK) {
        return std::nullopt;
    }
    if (len == sizeof(BlobV1) && b.version == 1) {
        b.driedMin = 0; // saved by firmware before the smart dry-out
    } else if (len != sizeof(b) || b.version != kBlobVersion) {
        ESP_LOGW(TAG, "unknown dry-out state (version %u, %u bytes), dropped", b.version, unsigned(len));
        return std::nullopt;
    }
    if (!validModeFan(b.mode, b.fan)) {
        return std::nullopt;
    }
    DryOutSaved s;
    s.mode         = static_cast<AcMode>(b.mode);
    s.fan          = static_cast<AcFan>(b.fan);
    s.setpoint     = clampSetpoint(b.setpoint);
    s.remainingMin = clampMinutes(b.remainingMin);
    s.driedMin     = clampMinutes(b.driedMin);
    return s;
}

void saveActive(const std::optional<DryOutSaved> &saved)
{
    nvs_handle_t h;
    esp_err_t    err = nvs_open(kNamespace, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (saved) {
            const Blob b{kBlobVersion, static_cast<uint8_t>(saved->mode), static_cast<uint8_t>(saved->fan),
                         saved->setpoint, saved->remainingMin, saved->driedMin};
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

std::optional<SelfCleanSaved> loadSelfClean()
{
    nvs_handle_t h;
    if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) {
        return std::nullopt;
    }
    CleanBlob b{};
    size_t    len = sizeof(b);
    esp_err_t err = nvs_get_blob(h, kKeyClean, &b, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(b) || b.version != kCleanBlobVersion || b.drying > 1 ||
        !validModeFan(b.mode, b.fan)) {
        return std::nullopt;
    }
    SelfCleanSaved s;
    s.drying       = b.drying == 1;
    s.mode         = static_cast<AcMode>(b.mode);
    s.fan          = static_cast<AcFan>(b.fan);
    s.setpoint     = clampSetpoint(b.setpoint);
    s.remainingMin = clampMinutes(b.remainingMin);
    s.driedMin     = clampMinutes(b.driedMin);
    return s;
}

void saveSelfClean(const std::optional<SelfCleanSaved> &saved)
{
    nvs_handle_t h;
    esp_err_t    err = nvs_open(kNamespace, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        if (saved) {
            const CleanBlob b{kCleanBlobVersion,
                              static_cast<uint8_t>(saved->drying ? 1 : 0),
                              static_cast<uint8_t>(saved->mode),
                              static_cast<uint8_t>(saved->fan),
                              saved->setpoint,
                              saved->remainingMin,
                              saved->driedMin};
            err = nvs_set_blob(h, kKeyClean, &b, sizeof(b));
        } else {
            err = nvs_erase_key(h, kKeyClean);
            if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        }
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "saving self clean state failed: %s", esp_err_to_name(err));
    }
}

} // namespace daibee::DryOutStore
