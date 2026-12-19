#pragma once
// Glue between the aircon backend and the Zigbee endpoint.
//   aircon state event  -> posted into the Zigbee task -> ZCL attributes/reports
//   ZCL attribute write -> AcCommand -> aircon command queue (non-blocking)

#include "ac/IAircon.h"
#include "util/RunHours.h"
#include "zigbee/ThermostatEp.h"

namespace daibee {

class Bridge {
public:
    explicit Bridge(IAircon &aircon);

    ThermostatEp &endpoint() { return endpoint_; }

    // Start the aircon backend; call from the Zigbee task once the stack is up.
    void startAircon();

    // Once a minute from the Zigbee task: advance and publish the running hours.
    void tick();

private:
    void onAcState(const AcState &state);
    void onZigbeeCommand(const AcCommand &cmd);
    void publishRunHours();

    IAircon     &aircon_;
    ThermostatEp endpoint_;
    RunHours     runHours_;
    uint32_t     publishedUnitHours_       = UINT32_MAX; // force the first publish
    uint32_t     publishedCompressorHours_ = UINT32_MAX;
};

} // namespace daibee
