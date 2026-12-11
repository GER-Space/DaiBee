#include "ac/S21Link.h"

#include <cstring>

#include "esp_log.h"

namespace daibee {

static const char *TAG = "S21Link";

static constexpr uint8_t STX = 0x02;
static constexpr uint8_t ETX = 0x03;
static constexpr uint8_t ENQ = 0x05;
static constexpr uint8_t ACK = 0x06;
static constexpr uint8_t NAK = 0x15;

// TODO(port): confirm against Faikout. Values are generous for a first test.
static constexpr uint32_t kAckTimeoutMs   = 200;
static constexpr uint32_t kFrameTimeoutMs = 500;

const char *toString(S21Result r)
{
    switch (r) {
    case S21Result::Ok:          return "ok";
    case S21Result::Timeout:     return "timeout";
    case S21Result::Nak:         return "nak";
    case S21Result::BadFrame:    return "bad frame";
    case S21Result::BadChecksum: return "bad checksum";
    }
    return "?";
}

bool S21Link::init(const Config &cfg)
{
    port_ = cfg.port;

    const uart_config_t uartCfg = {
        .baud_rate           = 2400,
        .data_bits           = UART_DATA_8_BITS,
        .parity              = UART_PARITY_EVEN,
        .stop_bits           = UART_STOP_BITS_2,
        .flow_ctrl           = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 0,
        .source_clk          = UART_SCLK_DEFAULT,
        .flags               = {},
    };

    if (uart_driver_install(port_, 256, 0, 0, nullptr, 0) != ESP_OK ||
        uart_param_config(port_, &uartCfg) != ESP_OK ||
        uart_set_pin(port_, cfg.txGpio, cfg.rxGpio, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "UART init failed");
        return false;
    }
    if (cfg.invert) {
        uart_set_line_inverse(port_, UART_SIGNAL_RXD_INV | UART_SIGNAL_TXD_INV);
    }
    ESP_LOGI(TAG, "UART%d ready: RX=%d TX=%d invert=%d (2400 8E2)", port_, cfg.rxGpio, cfg.txGpio, cfg.invert);
    return true;
}

uint8_t S21Link::checksum(const uint8_t *data, size_t len)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum = static_cast<uint8_t>(sum + data[i]);
    }
    // A checksum equal to ETX would look like the end of the frame.
    // TODO(port): verify this special case against Faikout.
    if (sum == ETX) {
        sum = ENQ;
    }
    return sum;
}

S21Result S21Link::readByte(uint8_t &b, uint32_t timeoutMs)
{
    int n = uart_read_bytes(port_, &b, 1, pdMS_TO_TICKS(timeoutMs));
    return n == 1 ? S21Result::Ok : S21Result::Timeout;
}

void S21Link::logFrame(const char *dir, const uint8_t *data, size_t len)
{
    char text[3 * (S21Frame::kMaxPayload + 6) + 1];
    size_t pos = 0;
    for (size_t i = 0; i < len && pos + 4 < sizeof(text); ++i) {
        pos += snprintf(text + pos, sizeof(text) - pos, "%02X ", data[i]);
    }
    text[pos] = 0;
    ESP_LOGD(TAG, "%s %s", dir, text);
}

S21Result S21Link::transact(const S21Frame &request, S21Frame &response, bool expectResponse)
{
    // Build request frame.
    uint8_t buf[S21Frame::kMaxPayload + 6];
    size_t  n = 0;
    buf[n++]  = STX;
    buf[n++]  = static_cast<uint8_t>(request.cmd[0]);
    buf[n++]  = static_cast<uint8_t>(request.cmd[1]);
    memcpy(buf + n, request.payload, request.length);
    n += request.length;
    buf[n] = checksum(buf + 1, n - 1);
    ++n;
    buf[n++] = ETX;

    uart_flush_input(port_);
    logFrame(">>", buf, n);
    uart_write_bytes(port_, buf, n);

    // Wait for ACK / NAK.
    uint8_t b = 0;
    if (readByte(b, kAckTimeoutMs) != S21Result::Ok) {
        return S21Result::Timeout;
    }
    if (b == NAK) {
        return S21Result::Nak;
    }
    if (b != ACK) {
        return S21Result::BadFrame;
    }
    if (!expectResponse) {
        response.length = 0;
        return S21Result::Ok;
    }

    // Read response frame up to ETX.
    uint8_t rx[S21Frame::kMaxPayload + 6];
    size_t  r = 0;
    do {
        if (readByte(b, kFrameTimeoutMs) != S21Result::Ok) {
            return S21Result::Timeout;
        }
        if (r == 0 && b != STX) {
            continue; // skip noise before STX
        }
        if (r >= sizeof(rx)) {
            return S21Result::BadFrame;
        }
        rx[r++] = b;
    } while (b != ETX || r < 5);
    logFrame("<<", rx, r);

    // rx = STX cmd0 cmd1 payload... checksum ETX
    if (checksum(rx + 1, r - 3) != rx[r - 2]) {
        return S21Result::BadChecksum;
    }
    uart_write_bytes(port_, &ACK, 1);

    response.cmd[0] = static_cast<char>(rx[1]);
    response.cmd[1] = static_cast<char>(rx[2]);
    response.length = r - 5;
    memcpy(response.payload, rx + 3, response.length);
    return S21Result::Ok;
}

} // namespace daibee
