#pragma once
// S21 link layer: UART setup and request/response framing.
//
// Frame layout (as documented by the Faikin/Faikout project):
//   STX | cmd0 | cmd1 | payload... | checksum | ETX
// The aircon answers a request with ACK, then sends its own frame whose
// first command byte is the request's first byte + 1 (F -> G, R -> S).
// The host acknowledges that frame with ACK.
//
// TODO(port): check the checksum special case and the timing constants against
// Faikout's S21 implementation before connecting a real aircon.

#include <cstddef>
#include <cstdint>

#include "driver/uart.h"

namespace daibee {

struct S21Frame {
    static constexpr size_t kMaxPayload = 32;
    char    cmd[2]           = {0, 0};
    uint8_t payload[kMaxPayload] = {};
    size_t  length           = 0; // payload length
};

enum class S21Result { Ok, Timeout, Nak, BadFrame, BadChecksum };

const char *toString(S21Result r);

class S21Link {
public:
    struct Config {
        uart_port_t port;
        int         rxGpio;
        int         txGpio;
        bool        invert;
    };

    bool init(const Config &cfg);

    // Send a request and wait for ACK and (if expectResponse) the response frame.
    // Control commands are only acknowledged; queries also return a frame.
    // TODO(port): confirm which commands answer with a frame.
    S21Result transact(const S21Frame &request, S21Frame &response, bool expectResponse = true);

    static uint8_t checksum(const uint8_t *data, size_t len);

private:
    S21Result readByte(uint8_t &b, uint32_t timeoutMs);
    void      logFrame(const char *dir, const uint8_t *data, size_t len);

    uart_port_t port_ = UART_NUM_1;
};

} // namespace daibee
