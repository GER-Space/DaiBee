#pragma once
// Glue between the aircon backend and the Zigbee endpoint.
//   aircon state event  -> posted into the Zigbee task -> ZCL attributes/reports
//   ZCL attribute write -> AcCommand -> aircon command queue (non-blocking)
// It also runs the board's own automation (running hours, dry-out after cooling, self clean).

#include <optional>

#include "ac/IAircon.h"
#include "bridge/DryOut.h"
#include "bridge/SelfClean.h"
#include "util/RunHours.h"
#include "zigbee/ThermostatEp.h"

namespace daibee {

class Bridge {
public:
    explicit Bridge(IAircon &aircon);

    ThermostatEp &endpoint() { return endpoint_; }

    // Start the aircon backend; call from the Zigbee task once the stack is up.
    void startAircon();

    // Once a minute from the Zigbee task: running hours, dry-out and self clean timers.
    void tick();

private:
    void onAcState(const AcState &state);
    void onZigbeeCommand(const AcCommand &cmd);
    void publishRunHours();
    void submit(const std::optional<AcCommand> &cmd, const char *what);
    void afterAutomation(); // persist and publish dry-out / self clean state when it changed
    void publishDryOut();
    void publishSelfClean();
    void onDryOutSetting(const cluster::DryOutWrite &w);
    void onSelfCleanWrite(bool start);

    IAircon     &aircon_;
    ThermostatEp endpoint_;
    RunHours     runHours_;
    uint32_t     publishedUnitHours_       = UINT32_MAX; // force the first publish
    uint32_t     publishedCompressorHours_ = UINT32_MAX;
    DryOut       dryOut_;
    SelfClean    selfClean_{dryOut_.settings()}; // after dryOut_: uses its settings
    std::optional<DryOutSaved>    storedDryOut_;    // what NVS holds
    std::optional<SelfCleanSaved> storedSelfClean_;
    std::optional<bool>           publishedDryOutActive_;
    std::optional<SelfCleanStatus> publishedSelfClean_;
};

} // namespace daibee
