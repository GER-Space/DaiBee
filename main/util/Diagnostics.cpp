#include "util/Diagnostics.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace daibee {

static const char *TAG = "Diagnostics";

static constexpr uint64_t kFirstSampleUs = 10ULL * 1000 * 1000;
static constexpr uint64_t kPeriodUs      = 60ULL * 1000 * 1000;
static constexpr unsigned kLogEvery      = 10; // samples

static Diagnostics::Sink  s_sink;
static esp_timer_handle_t s_timer   = nullptr;
static unsigned           s_samples = 0;

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
static configRUN_TIME_COUNTER_TYPE s_lastIdle  = 0;
static configRUN_TIME_COUNTER_TYPE s_lastTotal = 0;
#endif

uint8_t Diagnostics::resetReason()
{
    using cluster::ResetReason;
    ResetReason r;
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:    r = ResetReason::PowerOn; break;
    case ESP_RST_EXT:        r = ResetReason::External; break;
    case ESP_RST_SW:         r = ResetReason::Software; break;
    case ESP_RST_PANIC:
    case ESP_RST_CPU_LOCKUP: r = ResetReason::Crash; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:        r = ResetReason::Watchdog; break;
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH: r = ResetReason::Brownout; break;
    case ESP_RST_UNKNOWN:    r = ResetReason::Unknown; break;
    default:                 r = ResetReason::Other; break;
    }
    return static_cast<uint8_t>(r);
}

static uint8_t sampleCpuLoad()
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    // Unsigned differences stay correct across one counter wrap (32-bit µs: ~71 min).
    configRUN_TIME_COUNTER_TYPE idle  = ulTaskGetIdleRunTimeCounter();
    configRUN_TIME_COUNTER_TYPE total = portGET_RUN_TIME_COUNTER_VALUE();
    uint8_t load = cluster::cpuLoadPercent(static_cast<configRUN_TIME_COUNTER_TYPE>(idle - s_lastIdle),
                                           static_cast<configRUN_TIME_COUNTER_TYPE>(total - s_lastTotal));
    s_lastIdle  = idle;
    s_lastTotal = total;
    return load;
#else
    return cluster::kCpuLoadUnknown;
#endif
}

static void sample(void *)
{
    cluster::Diagnostics d{};
    d.freeHeap    = esp_get_free_heap_size();
    d.minFreeHeap = esp_get_minimum_free_heap_size();
    d.cpuLoad     = sampleCpuLoad();
    d.uptimeS     = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
    d.resetReason = Diagnostics::resetReason();

    if (s_samples++ % kLogEvery == 0) {
        ESP_LOGI(TAG, "heap free %lu (lowest %lu), cpu %u%%, up %lus, reset reason %u",
                 static_cast<unsigned long>(d.freeHeap), static_cast<unsigned long>(d.minFreeHeap), d.cpuLoad,
                 static_cast<unsigned long>(d.uptimeS), d.resetReason);
    } else {
        ESP_LOGD(TAG, "heap free %lu (lowest %lu), cpu %u%%", static_cast<unsigned long>(d.freeHeap),
                 static_cast<unsigned long>(d.minFreeHeap), d.cpuLoad);
    }
    if (s_sink) {
        s_sink(d);
    }
    esp_timer_start_once(s_timer, kPeriodUs);
}

void Diagnostics::start(Sink sink)
{
    if (s_timer) {
        return;
    }
    s_sink = std::move(sink);
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    s_lastIdle  = ulTaskGetIdleRunTimeCounter();
    s_lastTotal = portGET_RUN_TIME_COUNTER_VALUE();
#endif
    const esp_timer_create_args_t args = {
        .callback              = sample,
        .arg                   = nullptr,
        .dispatch_method       = ESP_TIMER_TASK,
        .name                  = "diagnostics",
        .skip_unhandled_events = true,
    };
    ESP_ERROR_CHECK(esp_timer_create(&args, &s_timer));
    ESP_ERROR_CHECK(esp_timer_start_once(s_timer, kFirstSampleUs));
}

} // namespace daibee
