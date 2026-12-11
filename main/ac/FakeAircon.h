#pragma once
// Simulated aircon for development without hardware.
// Applies commands immediately and slowly drifts the room temperature towards
// the setpoint while running, so Home Assistant shows something alive.

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "ac/IAircon.h"

namespace daibee {

class FakeAircon : public IAircon {
public:
    void start(StateListener listener) override;
    bool submit(const AcCommand &cmd) override;

private:
    static void taskEntry(void *self);
    void run();
    void simulateStep();
    void publish();

    QueueHandle_t queue_ = nullptr;
    StateListener listener_;
    AcState state_;
};

} // namespace daibee
