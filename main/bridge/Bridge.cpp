#include "bridge/Bridge.h"

#include "esp_log.h"

#include "zigbee/ZbDevice.h"

namespace daibee {

static const char *TAG = "Bridge";

Bridge::Bridge(IAircon &aircon)
    : aircon_(aircon), endpoint_([this](const AcCommand &cmd) { onZigbeeCommand(cmd); })
{
    runHours_.load();
    endpoint_.setRunHoursSink([this](const cluster::RunHoursWrite &w) {
        ZbDevice::post([this, w] {
            runHours_.set(w.counter, w.hours);
            publishedUnitHours_ = publishedCompressorHours_ = UINT32_MAX; // the write changed the attribute
            publishRunHours();
        });
    });
}

void Bridge::startAircon()
{
    publishRunHours();
    aircon_.start([this](const AcState &state) { onAcState(state); });
}

void Bridge::onAcState(const AcState &state)
{
    // Called from the aircon task: copy the state and publish it in the Zigbee task.
    ZbDevice::post([this, state] {
        runHours_.onState(state);
        endpoint_.publish(state);
    });
}

void Bridge::tick()
{
    runHours_.tick();
    publishRunHours();
}

void Bridge::publishRunHours()
{
    const uint32_t unit = runHours_.unitHours();
    const uint32_t comp = runHours_.compressorHours();
    if (unit == publishedUnitHours_ && comp == publishedCompressorHours_) {
        return;
    }
    endpoint_.publishRunHours(unit, comp);
    publishedUnitHours_       = unit;
    publishedCompressorHours_ = comp;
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
