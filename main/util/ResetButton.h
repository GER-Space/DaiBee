#pragma once
// Long-press on the BOOT button -> Zigbee factory reset (leave network, re-pair).
// Interrupt driven: the ISR only notifies a small task that measures the hold time.

namespace daibee {

class ResetButton {
public:
    static void start();
};

} // namespace daibee
