#pragma once
// Zigbee stack lifecycle: router config, commissioning, signal and ZCL callbacks.

#include <functional>

#include "esp_zigbee.h"

namespace daibee {

class ThermostatEp;

class ZbDevice {
public:
    // Run `fn` inside the Zigbee task (thread-safe, from any task).
    static bool post(std::function<void()> fn);

    // Start the Zigbee task with the given endpoint. Call once.
    // `onStackReady` runs in the Zigbee task once the stack accepts posted work;
    // start event sources (aircon backend) there.
    static void start(ThermostatEp &endpoint, std::function<void()> onStackReady);

    // Leave the network, wipe Zigbee data and reboot (from any task).
    static void factoryReset();

private:
    static void taskMain(void *);
    static bool onSignal(const ezb_app_signal_t *signal);
    static void onZclAction(ezb_zcl_core_action_callback_id_t id, void *message);
    static void commission(uint8_t mode);
    static void commissionLater(uint8_t mode, uint32_t delayMs);
    static void onNetworkReady();
};

} // namespace daibee
