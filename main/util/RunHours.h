#pragma once
// Running-hours counters for the aircon (unit on, compressor running), kept in NVS so
// they survive restarts and power cuts. Meant for a filter cleaning reminder in HA:
// the user resets the counter after cleaning.
//
// Saved every 10 minutes while a counter changes (and at once when set), so a power
// cut loses at most 10 minutes. Zigbee task only.

#include <cstdint>

#include "ac/AcState.h"
#include "util/RunCounter.h"
#include "zigbee/DaiBeeCluster.h"

namespace daibee {

class RunHours {
public:
    // Load the counters from NVS (nvs_flash_init must have run).
    void load();

    // Aircon state changed.
    void onState(const AcState &s);

    // Periodic update (once a minute); saves when due.
    void tick();

    // Set a counter (0 = reset after cleaning) and save at once.
    void set(cluster::RunCounterId id, uint32_t hours);

    uint32_t unitHours() const { return unit_.hours(); }
    uint32_t compressorHours() const { return compressor_.hours(); }

private:
    void save(bool force);

    RunCounter unit_;
    RunCounter compressor_;
    uint32_t   savedUnit_       = 0; // seconds
    uint32_t   savedCompressor_ = 0;
    uint64_t   lastSaveMs_      = 0;
};

} // namespace daibee
