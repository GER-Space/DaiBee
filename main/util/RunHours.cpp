#include "util/RunHours.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

namespace daibee {

static const char *TAG = "RunHours";

static constexpr const char *kNamespace     = "daibee";
static constexpr const char *kKeyUnit       = "run_unit";  // seconds
static constexpr const char *kKeyCompressor = "run_comp";  // seconds
static constexpr uint64_t    kSaveEveryMs   = 10ULL * 60 * 1000;

static uint64_t nowMs() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }

void RunHours::load()
{
    nvs_handle_t h;
    if (nvs_open(kNamespace, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, kKeyUnit, &savedUnit_);
        nvs_get_u32(h, kKeyCompressor, &savedCompressor_);
        nvs_close(h);
    } // else: first boot, nothing saved yet
    unit_.restore(savedUnit_);
    compressor_.restore(savedCompressor_);
    lastSaveMs_ = nowMs();
    ESP_LOGI(TAG, "loaded: unit %lu h, compressor %lu h", static_cast<unsigned long>(unit_.hours()),
             static_cast<unsigned long>(compressor_.hours()));
}

void RunHours::onState(const AcState &s)
{
    const uint64_t now = nowMs();
    unit_.set(cluster::unitRunning(s), now);
    compressor_.set(cluster::compressorRunning(s), now);
}

void RunHours::tick()
{
    const uint64_t now = nowMs();
    unit_.advance(now);
    compressor_.advance(now);
    save(false);
}

void RunHours::set(cluster::RunCounterId id, uint32_t hours)
{
    RunCounter &c = id == cluster::RunCounterId::Unit ? unit_ : compressor_;
    c.setHours(hours, nowMs());
    ESP_LOGI(TAG, "%s hours set to %lu", id == cluster::RunCounterId::Unit ? "unit" : "compressor",
             static_cast<unsigned long>(c.hours()));
    save(true);
}

void RunHours::save(bool force)
{
    const uint64_t now  = nowMs();
    const uint32_t unit = unit_.seconds();
    const uint32_t comp = compressor_.seconds();
    if (unit == savedUnit_ && comp == savedCompressor_) {
        return;
    }
    if (!force && now - lastSaveMs_ < kSaveEveryMs) {
        return;
    }
    nvs_handle_t h;
    esp_err_t    err = nvs_open(kNamespace, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u32(h, kKeyUnit, unit);
        if (err == ESP_OK) err = nvs_set_u32(h, kKeyCompressor, comp);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save failed: %s", esp_err_to_name(err));
        return; // retry on the next tick
    }
    savedUnit_       = unit;
    savedCompressor_ = comp;
    lastSaveMs_      = now;
    ESP_LOGD(TAG, "saved: unit %lus, compressor %lus", static_cast<unsigned long>(unit),
             static_cast<unsigned long>(comp));
}

} // namespace daibee
