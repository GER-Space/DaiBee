#pragma once
// Zigbee endpoint that exposes the aircon to ZHA with standard clusters:
//   Basic, Identify, Thermostat (0x0201), Fan Control (0x0202), OTA client.
// ZHA turns Thermostat + Fan Control into a climate entity without a quirk.
//
// All methods run in the Zigbee task context.

#include <functional>

#include "esp_zigbee.h"

#include "ac/AcState.h"

namespace daibee {

class ThermostatEp {
public:
    static constexpr uint8_t kEndpoint = 1;

    using CommandSink = std::function<void(const AcCommand &)>;

    explicit ThermostatEp(CommandSink sink) : sink_(std::move(sink)) {}

    // Build the endpoint descriptor (clusters + attributes).
    ezb_af_ep_desc_t createEndpoint();

    // Push aircon state into the ZCL attributes (triggers reports to ZHA).
    void publish(const AcState &state);

    // Attribute written by the coordinator. Returns the ZCL status for the write.
    ezb_zcl_status_t onSetAttr(const ezb_zcl_set_attr_value_message_t &msg);

    // Thermostat SetpointRaiseLower command.
    ezb_zcl_status_t onSetpointCommand(const ezb_zcl_thermostat_setpoint_message_t &msg);

private:
    void setAttr(uint16_t cluster, uint16_t attr, void *value);

    CommandSink sink_;
    AcState     last_;          // last state published, used for mode-dependent mapping
    bool        publishing_ = false;
};

} // namespace daibee
