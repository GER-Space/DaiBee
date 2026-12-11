#pragma once
// Interface every aircon backend implements (fake, S21, later maybe X50A).
//
// Event driven: the backend calls the listener whenever the aircon state changes.
// Commands are queued and applied asynchronously by the backend's own task, so
// callers (e.g. the Zigbee stack) never block on UART timing.

#include <functional>

#include "ac/AcState.h"

namespace daibee {

class IAircon {
public:
    using StateListener = std::function<void(const AcState &)>;

    virtual ~IAircon() = default;

    // Start the backend task. The listener is called from the backend task.
    virtual void start(StateListener listener) = 0;

    // Queue a change request. Returns false if the queue is full.
    virtual bool submit(const AcCommand &cmd) = 0;
};

} // namespace daibee
