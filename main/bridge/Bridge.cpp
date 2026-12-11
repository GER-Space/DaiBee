#include "bridge/Bridge.h"

#include "esp_log.h"

#include "zigbee/ZbDevice.h"

namespace daibee {

static const char *TAG = "Bridge";

Bridge::Bridge(IAircon &aircon)
    : aircon_(aircon), endpoint_([this](const AcCommand &cmd) { onZigbeeCommand(cmd); })
{
}

void Bridge::startAircon()
{
    aircon_.start([this](const AcState &state) { onAcState(state); });
}

void Bridge::onAcState(const AcState &state)
{
    // Called from the aircon task: copy the state and publish it in the Zigbee task.
    ZbDevice::post([this, state] { endpoint_.publish(state); });
}

void Bridge::onZigbeeCommand(const AcCommand &cmd)
{
    // Called from the Zigbee task: never block here, just queue for the aircon task.
    if (cmd.empty()) {
        return;
    }
    if (!aircon_.submit(cmd)) {
        ESP_LOGW(TAG, "aircon command queue full, command dropped");
    }
}

} // namespace daibee
