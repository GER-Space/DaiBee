#pragma once
// Glue between the aircon backend and the Zigbee endpoint.
//   aircon state event  -> posted into the Zigbee task -> ZCL attributes/reports
//   ZCL attribute write -> AcCommand -> aircon command queue (non-blocking)

#include "ac/IAircon.h"
#include "zigbee/ThermostatEp.h"

namespace daibee {

class Bridge {
public:
    explicit Bridge(IAircon &aircon);

    ThermostatEp &endpoint() { return endpoint_; }

    // Start the aircon backend; call from the Zigbee task once the stack is up.
    void startAircon();

private:
    void onAcState(const AcState &state);
    void onZigbeeCommand(const AcCommand &cmd);

    IAircon     &aircon_;
    ThermostatEp endpoint_;
};

} // namespace daibee
