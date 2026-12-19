// DaiBee - Zigbee bridge for Daikin aircons with an S21 port.
//
//   aircon backend (fake / S21)  <->  Bridge  <->  ThermostatEp  <->  Zigbee stack  <->  ZHA

#include <type_traits>

#include "esp_log.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "ac/FakeAircon.h"
#include "ac/S21Aircon.h"
#include "bridge/Bridge.h"
#include "util/Diagnostics.h"
#include "util/ResetButton.h"
#include "zigbee/ZbDevice.h"

using namespace daibee;

static const char *TAG = "DaiBee";

// Commands travel through FreeRTOS queues, which copy bytes.
static_assert(std::is_trivially_copyable_v<AcCommand>, "AcCommand must be trivially copyable");

static IAircon &createAircon()
{
#if CONFIG_DAIBEE_AIRCON_S21
#ifdef CONFIG_DAIBEE_S21_INVERT
    constexpr bool kInvert = true;
#else
    constexpr bool kInvert = false;
#endif
    static S21Aircon aircon({
        .port   = static_cast<uart_port_t>(CONFIG_DAIBEE_S21_UART_PORT),
        .rxGpio = CONFIG_DAIBEE_S21_RX_GPIO,
        .txGpio = CONFIG_DAIBEE_S21_TX_GPIO,
        .invert = kInvert,
    });
    ESP_LOGI(TAG, "backend: S21");
#else
    static FakeAircon aircon;
    ESP_LOGI(TAG, "backend: fake aircon");
#endif
    return aircon;
}

extern "C" void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    static Bridge bridge(createAircon());

    ZbDevice::start(bridge.endpoint(), [] { bridge.startAircon(); });
    ResetButton::start();
    Diagnostics::start([](const cluster::Diagnostics &d) {
        ZbDevice::post([d] {
            bridge.endpoint().publishDiagnostics(d);
            bridge.tick(); // running hours, same once-a-minute rhythm
        });
    });
}
