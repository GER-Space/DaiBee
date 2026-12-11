#include "util/ResetButton.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "zigbee/ZbDevice.h"

namespace daibee {

static const char  *TAG    = "ResetButton";
static TaskHandle_t s_task = nullptr;

static constexpr gpio_num_t kGpio = static_cast<gpio_num_t>(CONFIG_DAIBEE_RESET_GPIO);

static void IRAM_ATTR isr(void *)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

static bool pressed()
{
    return gpio_get_level(kGpio) == 0; // active low
}

static void task(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (!pressed()) {
            continue;
        }
        // Wait for release (next edge) or the hold time, whichever comes first.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CONFIG_DAIBEE_RESET_HOLD_MS));
        if (pressed()) {
            ESP_LOGW(TAG, "button held for %d ms", CONFIG_DAIBEE_RESET_HOLD_MS);
            ZbDevice::factoryReset();
        }
    }
}

void ResetButton::start()
{
    xTaskCreate(task, "reset_btn", 2560, nullptr, 3, &s_task);

    gpio_config_t cfg = {};
    cfg.pin_bit_mask  = 1ULL << kGpio;
    cfg.mode          = GPIO_MODE_INPUT;
    cfg.pull_up_en    = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type     = GPIO_INTR_ANYEDGE;
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(kGpio, isr, nullptr));
}

} // namespace daibee
