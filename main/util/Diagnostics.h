#pragma once
// Board health for the DaiBee cluster: free heap, lowest free heap, CPU load,
// uptime and the reason for the last start. Sampled by an esp_timer; the sink
// is called from the esp_timer task and has to hand the values to the Zigbee task.

#include <functional>

#include "zigbee/DaiBeeCluster.h"

namespace daibee {

class Diagnostics {
public:
    using Sink = std::function<void(const cluster::Diagnostics &)>;

    // First sample after 10 s, then every 60 s.
    static void start(Sink sink);

    // Reset reason of this boot, as cluster::ResetReason.
    static uint8_t resetReason();
};

} // namespace daibee
