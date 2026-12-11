#pragma once
// S21 link layer: UART setup and request/response framing.
//
// Frame layout and checksum: see S21Protocol.h.
// The aircon answers a request with ACK (or NAK). Read commands (F, R) then
// send a reply frame (G, S) that the host acknowledges with ACK; write
// commands (D) are only acknowledged.

#include <cstddef>
#include <cstdint>

#include "driver/uart.h"

#include "ac/S21Protocol.h"

namespace daibee {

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

    // Send a request and wait for ACK and (if expectResponse) the reply frame.
    S21Result transact(const S21Frame &request, S21Frame &response, bool expectResponse = true);

private:
    S21Result readByte(uint8_t &b, uint32_t timeoutMs);
    void      logFrame(const char *dir, const uint8_t *data, size_t len);

    uart_port_t port_ = UART_NUM_1;
};

} // namespace daibee
