#include "ac/S21Protocol.h"

#include <cstring>

namespace daibee {

S21Frame S21Frame::make(char c0, char c1, const uint8_t *data, size_t len)
{
    S21Frame f;
    f.cmd[0] = c0;
    f.cmd[1] = c1;
    f.length = len > kMaxPayload ? kMaxPayload : len;
    if (data && f.length) {
        memcpy(f.payload, data, f.length);
    }
    return f;
}

namespace s21 {

uint8_t checksum(const uint8_t *data, size_t len)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum = static_cast<uint8_t>(sum + data[i]);
    }
    // Control bytes cannot appear on the wire: they are sent as value + 2.
    if (sum == STX || sum == ETX || sum == ACK || sum == NAK) {
        sum = static_cast<uint8_t>(sum + 2);
    }
    return sum;
}

// --- setpoint ------------------------------------------------------------------
// '@' (0x40) = 18.0 C, one step per 0.5 C: tenths = (b - 28) * 5.

static constexpr int16_t kEncodeMin = 1800; // '@' 18.0 C, documented lower end
static constexpr int16_t kEncodeMax = 3000; // 'X' 30.0 C, documented upper end

std::optional<int16_t> decodeSetpoint(uint8_t b)
{
    if (b < 0x30 || b >= 0x80) { // 0x80 / 0xC0 are special dry/humidify values
        return std::nullopt;
    }
    return static_cast<int16_t>((b - 28) * 50);
}

uint8_t encodeSetpoint(int16_t centi)
{
    if (centi < kEncodeMin) centi = kEncodeMin;
    if (centi > kEncodeMax) centi = kEncodeMax;
    int steps = (centi + 25) / 50; // nearest 0.5 C
    return static_cast<uint8_t>(28 + steps);
}

// --- numbers ---------------------------------------------------------------------

std::optional<int> decodeReversedNumber(const uint8_t *p, size_t len)
{
    if (!p || len == 0) {
        return std::nullopt;
    }
    int    sign   = 1;
    size_t digits = len;
    if (p[len - 1] == '+' || p[len - 1] == '-') {
        sign   = p[len - 1] == '-' ? -1 : 1;
        digits = len - 1;
    }
    if (digits == 0) {
        return std::nullopt;
    }
    int value = 0;
    for (size_t i = digits; i-- > 0;) { // most significant digit is last on the wire
        if (p[i] < '0' || p[i] > '9') {
            return std::nullopt;
        }
        value = value * 10 + (p[i] - '0');
    }
    return sign * value;
}

std::optional<int16_t> decodeG9Temp(uint8_t b)
{
    if (b == 0xFF || b == 0x00) {
        return std::nullopt;
    }
    return static_cast<int16_t>((static_cast<int>(b) - 0x80) * 50);
}

// --- mode / fan ----------------------------------------------------------------

std::optional<AcMode> decodeMode(uint8_t b)
{
    switch (b) {
    case '0': // auto, currently cooling
    case '1':
    case '7': // auto, currently heating
        return AcMode::Auto;
    case '2': return AcMode::Dry;
    case '3': return AcMode::Cool;
    case '4': return AcMode::Heat;
    case '6': return AcMode::Fan;
    default:  return std::nullopt;
    }
}

uint8_t encodeMode(AcMode m)
{
    switch (m) {
    case AcMode::Auto: return '1';
    case AcMode::Dry:  return '2';
    case AcMode::Cool: return '3';
    case AcMode::Heat: return '4';
    case AcMode::Fan:  return '6';
    }
    return '1';
}

std::optional<AcFan> decodeFan(uint8_t b)
{
    switch (b) {
    case 'A': return AcFan::Auto;
    case 'B': return AcFan::Quiet;
    case '3': return AcFan::Speed1;
    case '4': return AcFan::Speed2;
    case '5': return AcFan::Speed3;
    case '6': return AcFan::Speed4;
    case '7': return AcFan::Speed5;
    default:  return std::nullopt;
    }
}

uint8_t encodeFan(AcFan f)
{
    switch (f) {
    case AcFan::Auto:   return 'A';
    case AcFan::Quiet:  return 'B';
    case AcFan::Speed1: return '3';
    case AcFan::Speed2: return '4';
    case AcFan::Speed3: return '5';
    case AcFan::Speed4: return '6';
    case AcFan::Speed5: return '7';
    }
    return 'A';
}

// --- frames --------------------------------------------------------------------

static std::optional<int16_t> tenthsToCenti(std::optional<int> tenths)
{
    if (!tenths) {
        return std::nullopt;
    }
    return static_cast<int16_t>(*tenths * 10);
}

bool Codec::decode(const S21Frame &rsp, AcState &st)
{
    const uint8_t *p = rsp.payload;
    const size_t   n = rsp.length;

    if (rsp.cmd[0] == 'G') {
        switch (rsp.cmd[1]) {
        case '1': {
            if (n < 4) return false;
            st.power = p[0] == '1';
            if (auto m = decodeMode(p[1])) st.mode = *m;
            if (auto sp = decodeSetpoint(p[2])) st.setpoint = *sp;
            if (auto f = decodeFan(p[3])) {
                // G1 reports quiet as auto; SG knows better.
                st.fan = (*f == AcFan::Auto && haveRG_ && quietFromRG_) ? AcFan::Quiet : *f;
            }
            return true;
        }
        case '5': {
            if (n < 1) return false;
            uint8_t v = p[0] & 0x0F;
            st.swingV = v & 0x01;
            st.swingH = v & 0x02;
            return true;
        }
        case '6':
            if (n < 4) return false;
            lastG6_    = rsp;
            st.powerful = p[0] & 0x02;
            return true;
        case '7':
            if (n < 2) return false;
            lastG7_  = rsp;
            st.econo = p[1] == '2';
            return true;
        case '9':
            if (n < 2) return false;
            if (!haveRoomFromRH_) {
                if (auto t = decodeG9Temp(p[0])) st.roomTemp = *t;
            }
            if (!haveOutdoorFromRa_) {
                if (auto t = decodeG9Temp(p[1])) st.outdoorTemp = *t;
            }
            return true;
        default:
            return false;
        }
    }

    if (rsp.cmd[0] == 'S') {
        switch (rsp.cmd[1]) {
        case 'H':
            if (auto t = tenthsToCenti(decodeReversedNumber(p, n))) {
                st.roomTemp     = *t;
                haveRoomFromRH_ = true;
                return true;
            }
            return false;
        case 'a':
            if (auto t = tenthsToCenti(decodeReversedNumber(p, n))) {
                st.outdoorTemp     = *t;
                haveOutdoorFromRa_ = true;
                return true;
            }
            return false;
        case 'I':
            if (auto t = tenthsToCenti(decodeReversedNumber(p, n))) {
                st.coilTemp = *t;
                return true;
            }
            return false;
        case 'd':
            if (auto hz = decodeReversedNumber(p, n)) {
                if (*hz == 999) {
                    return true; // some units answer "999" when they have no frequency to report
                }
                st.compressorHz = static_cast<uint16_t>(*hz < 0 ? 0 : *hz);
                st.compressorOn = *hz > 0;
                return true;
            }
            return false;
        case 'G':
            if (n < 1) return false;
            haveRG_      = true;
            quietFromRG_ = p[0] == 'B';
            if (quietFromRG_) {
                st.fan = AcFan::Quiet;
            } else if (auto f = decodeFan(p[0])) {
                st.fan = *f;
            }
            return true;
        default:
            return false;
        }
    }
    return false;
}

S21Frame Codec::encodeD1(const AcState &t) const
{
    const uint8_t data[4] = {
        static_cast<uint8_t>(t.power ? '1' : '0'),
        encodeMode(t.mode),
        encodeSetpoint(t.setpoint),
        encodeFan(t.fan),
    };
    return S21Frame::make('D', '1', data, sizeof(data));
}

S21Frame Codec::encodeD5(const AcState &t) const
{
    uint8_t swing = (t.swingV && t.swingH) ? 7 : (t.swingV ? 1 : 0) | (t.swingH ? 2 : 0);
    const uint8_t data[4] = {
        static_cast<uint8_t>('0' + swing),
        static_cast<uint8_t>(swing ? '?' : '0'),
        '0', // humidity off (units without humidifier)
        '0',
    };
    return S21Frame::make('D', '5', data, sizeof(data));
}

std::optional<S21Frame> Codec::encodeD6(const AcState &t) const
{
    if (!lastG6_) {
        return std::nullopt;
    }
    S21Frame f = S21Frame::make('D', '6', lastG6_->payload, 4);
    f.payload[0] = static_cast<uint8_t>((f.payload[0] & ~0x02) | (t.powerful ? 0x02 : 0x00));
    return f;
}

std::optional<S21Frame> Codec::encodeD7(const AcState &t) const
{
    if (!lastG7_) {
        return std::nullopt;
    }
    const uint8_t data[4] = {
        lastG7_->payload[0], // keep demand setting
        static_cast<uint8_t>(t.econo ? '2' : '0'),
        '0',
        '0',
    };
    return S21Frame::make('D', '7', data, sizeof(data));
}

} // namespace s21
} // namespace daibee
