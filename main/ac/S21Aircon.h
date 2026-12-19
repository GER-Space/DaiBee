#pragma once
// Aircon backend for the Daikin S21 port.
//
// The task polls the aircon periodically and publishes state changes; queued
// commands are sent between polls. UART timing never reaches the Zigbee task.
//
// Layers: S21Link (UART, framing, ACK) -> s21::Codec (encode/decode) -> this class.

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "ac/IAircon.h"
#include "ac/S21Link.h"
#include "ac/S21Protocol.h"

namespace daibee {

class S21Aircon : public IAircon {
public:
    explicit S21Aircon(const S21Link::Config &cfg) : cfg_(cfg) {}

    void start(StateListener listener) override;
    bool submit(const AcCommand &cmd) override;

    // One entry of the poll set. Commands the unit NAKs repeatedly are dropped,
    // so units without e.g. RH fall back to F9 automatically.
    struct Query {
        char c0, c1;
        bool fallback;     // only polled while a preferred query is unsupported
        int  naks;
        bool unsupported;
    };

private:
    static void taskEntry(void *self);
    void run();
    void poll();
    bool query(Query &q);
    bool supported(char c0, char c1) const;
    void send(const AcCommand &cmd);
    bool write(const S21Frame &frame);
    void publishIfChanged();

    S21Link::Config cfg_;
    S21Link         link_;
    s21::Codec      codec_;
    QueueHandle_t   queue_ = nullptr;
    StateListener   listener_;
    AcState         state_;
    AcState         published_;
    bool            havePublished_ = false;
    int             failedPolls_   = 0;
    // Polls until the state is published even if unchanged, after a command. HA has
    // already stored the value it wrote; when the unit did not take it over (rounded,
    // refused, already set) only a publish puts the real value back.
    int             forcePublishIn_ = 0;
};

} // namespace daibee
