#pragma once
// Aircon backend for the Daikin S21 port.
//
// The task polls the aircon periodically and publishes state changes; queued
// commands are sent between polls. UART timing never reaches the Zigbee task.
//
// The link layer (framing, ACK handling) lives in S21Link. The protocol codec
// (which commands to poll, how to decode/encode them) lives in S21Codec and
// still has to be ported from Faikout.

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "ac/IAircon.h"
#include "ac/S21Link.h"

namespace daibee {

// Protocol codec. Everything here is a port target from Faikout.
namespace S21Codec {
    // Queries sent on every poll cycle, e.g. {'F','1'}.
    // TODO(port): fill in from Faikout (basic status, room temp, outdoor temp, ...).
    extern const char kPollQueries[][2];
    extern const size_t kPollQueryCount;

    // Decode one response into the state. Return false if the frame is unknown.
    // TODO(port)
    bool decode(const S21Frame &response, AcState &state);

    // Build the control frame(s) that bring the aircon to `target`.
    // Return the number of frames written to `out`.
    // TODO(port)
    size_t encode(const AcState &target, S21Frame *out, size_t maxFrames);
}

class S21Aircon : public IAircon {
public:
    explicit S21Aircon(const S21Link::Config &cfg) : cfg_(cfg) {}

    void start(StateListener listener) override;
    bool submit(const AcCommand &cmd) override;

private:
    static void taskEntry(void *self);
    void run();
    void poll();
    void send(const AcCommand &cmd);
    void publishIfChanged();

    S21Link::Config cfg_;
    S21Link         link_;
    QueueHandle_t   queue_ = nullptr;
    StateListener   listener_;
    AcState         state_;
    AcState         published_;
    bool            havePublished_ = false;
    int             failedPolls_   = 0;
};

} // namespace daibee
