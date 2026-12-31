#pragma once
// Zigbee endpoint that exposes the aircon to ZHA:
//   Basic, Identify, Thermostat (0x0201), Fan Control (0x0202), OTA client,
//   and the manufacturer-specific DaiBee cluster 0xFC00 (see DaiBeeCluster.h).
// ZHA turns Thermostat + Fan Control into a climate entity without a quirk; the
// DaiBee quirk (custom_components/daibee/quirk.py) adds entities for the 0xFC00 attributes.
//
// All methods run in the Zigbee task context.

#include <functional>
#include <optional>

#include "esp_zigbee.h"

#include "freertos/FreeRTOS.h"

#include "ac/AcState.h"
#include "bridge/SelfClean.h"
#include "zigbee/DaiBeeCluster.h"
#include "zigbee/ThermostatSetpoints.h"

namespace daibee {

class ThermostatEp {
public:
    static constexpr uint8_t kEndpoint = 1;

    using CommandSink = std::function<void(const AcCommand &)>;

    // Write to run_hours / compressor_hours. Called inside the stack's write callback:
    // hand the work to the Zigbee task queue, do not set attributes from here.
    using RunHoursSink = std::function<void(const cluster::RunHoursWrite &)>;

    // Write to dry_out_enabled / dry_out_minutes / smart_dry_out (validated). Same rules
    // as RunHoursSink.
    using DryOutSink = std::function<void(const cluster::DryOutWrite &)>;

    // Write to self_clean: true = start, false = stop. Same rules as RunHoursSink.
    using SelfCleanSink = std::function<void(bool start)>;

    explicit ThermostatEp(CommandSink sink) : sink_(std::move(sink)) {}

    void setRunHoursSink(RunHoursSink sink) { runHoursSink_ = std::move(sink); }
    void setDryOutSink(DryOutSink sink) { dryOutSink_ = std::move(sink); }
    void setSelfCleanSink(SelfCleanSink sink) { selfCleanSink_ = std::move(sink); }

    // Build the endpoint descriptor (clusters + attributes).
    ezb_af_ep_desc_t createEndpoint();

    // Push aircon state into the ZCL attributes (triggers reports to ZHA).
    void publish(const AcState &state);

    // Attribute written by the coordinator. Returns the ZCL status for the write.
    ezb_zcl_status_t onSetAttr(const ezb_zcl_set_attr_value_message_t &msg);

    // Thermostat SetpointRaiseLower command.
    ezb_zcl_status_t onSetpointCommand(const ezb_zcl_thermostat_setpoint_message_t &msg);

    // Write to a DaiBee cluster attribute. The stack may report one write through
    // two callbacks (core set-attr and the custom cluster handler); `path` names
    // the one used, duplicates are dropped.
    ezb_zcl_status_t onDaiBeeWrite(uint16_t attr, const void *value, const char *path);

    // Board health (free heap, CPU load, ...) into the DaiBee cluster. Zigbee task only.
    void publishDiagnostics(const cluster::Diagnostics &d);

    // Running-hours counters into the DaiBee cluster. Zigbee task only.
    void publishRunHours(uint32_t unitHours, uint32_t compressorHours);

    // Dry-out settings and state into the DaiBee cluster. Zigbee task only.
    void publishDryOut(bool enabled, uint16_t minutes, bool active, bool smart);

    // Self clean state into the DaiBee cluster. Zigbee task only.
    void publishSelfClean(bool active, SelfCleanStatus status);

private:
    void setAttr(uint16_t cluster, uint16_t attr, void *value, uint16_t manufCode = EZB_ZCL_STD_MANUF_CODE);
    void addDaiBeeCluster(ezb_af_ep_desc_t ep);
    void setSetpoints(const ZclSetpoints &sp);
    void expectModeChange(const AcCommand &cmd);
    void restoreLater(const char *why);

    CommandSink  sink_;
    RunHoursSink runHoursSink_;
    DryOutSink   dryOutSink_;
    SelfCleanSink selfCleanSink_;
    AcState      last_;          // last state published, used for mode-dependent mapping
    ZclSetpoints seenSetpoints_{last_.setpoint, last_.setpoint}; // last published or accepted setpoints
    bool        publishing_ = false;

    // Last DaiBee write, to drop the same write arriving through the second callback.
    uint16_t   lastWriteAttr_  = 0xFFFF;
    uint8_t    lastWriteValue_ = 0;
    TickType_t lastWriteTick_  = 0;
};

} // namespace daibee
