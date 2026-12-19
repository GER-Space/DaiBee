#include "ac/FakeAircon.h"

#include "esp_log.h"

namespace daibee {

static const char *TAG = "FakeAircon";

static constexpr TickType_t kSimulationPeriod = pdMS_TO_TICKS(10000);

void FakeAircon::start(StateListener listener)
{
    listener_ = std::move(listener);

    state_.online      = true;
    state_.roomTemp    = 2150;
    state_.outdoorTemp = 800;

    queue_ = xQueueCreate(8, sizeof(AcCommand));
    configASSERT(queue_);
    xTaskCreate(&FakeAircon::taskEntry, "fake_ac", 3072, this, 4, nullptr);
}

bool FakeAircon::submit(const AcCommand &cmd)
{
    return queue_ && xQueueSend(queue_, &cmd, 0) == pdTRUE;
}

void FakeAircon::taskEntry(void *self)
{
    static_cast<FakeAircon *>(self)->run();
}

void FakeAircon::run()
{
    publish(); // initial state

    AcCommand cmd;
    for (;;) {
        // Wake up on a command, or after the simulation period.
        if (xQueueReceive(queue_, &cmd, kSimulationPeriod) == pdTRUE) {
            cmd.applyTo(state_);
            state_.setpoint = clampSetpoint(state_.setpoint);
            ESP_LOGI(TAG, "command -> power=%d mode=%s setpoint=%d fan=%s", state_.power, toString(state_.mode),
                     state_.setpoint, toString(state_.fan));
            publish(); // always: HA stored what it wrote, this puts the applied value back
        } else {
            simulateStep();
        }
    }
}

void FakeAircon::simulateStep()
{
    AcState before = state_;
    int16_t room   = state_.roomTemp.value_or(2100);

    bool heating = state_.power && (state_.mode == AcMode::Heat || (state_.mode == AcMode::Auto && room < state_.setpoint));
    bool cooling = state_.power && (state_.mode == AcMode::Cool || state_.mode == AcMode::Dry ||
                                    (state_.mode == AcMode::Auto && room > state_.setpoint));

    int diff               = state_.setpoint - room;
    state_.compressorOn    = (heating && diff > 30) || (cooling && diff < -30);

    if (state_.compressorOn) {
        room += heating ? 10 : -10;                     // 0.1 degC per step towards the setpoint
    } else if (!state_.power) {
        int outdoor = state_.outdoorTemp.value_or(800);
        room += (outdoor > room) ? 2 : (outdoor < room ? -2 : 0); // drift slowly towards outside
    }
    state_.roomTemp = static_cast<int16_t>(room);

    if (!(before == state_)) {
        publish();
    }
}

void FakeAircon::publish()
{
    if (listener_) {
        listener_(state_);
    }
}

} // namespace daibee
