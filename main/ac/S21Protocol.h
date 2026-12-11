#pragma once
// Daikin S21 protocol codec.
//
// Pure C++ without ESP-IDF dependencies, so it can be unit tested on the host
// (see test/). Written from the public protocol documentation of the Faikout
// project (codeberg.org/RevK/ESP32-Faikout/wiki/S21-Protocol).
//
// Summary of what is used here:
//   frame      STX | c0 c1 | payload | checksum | ETX
//   checksum   sum of c0..payload; values 0x02/0x03/0x06/0x15 are sent +2
//   F<x>       read, answered by G<x>;  D<x> write, answered by ACK only
//   R<x>       sensor read, answered by S<x>, value as reversed ASCII digits
//
//   G1  power '0'/'1', mode, setpoint ('@' = 18.0 C, +1 per 0.5 C), fan
//   G5  swing: byte0 '0' off, '1' vertical, '2' horizontal, '7' both
//   G6  special modes, bit 0x02 of byte0 = powerful
//   G7  byte1 '2' = econo on
//   G9  indoor/outdoor temp as 0x80 + 2 * degC (fallback for RH/Ra)
//   SH  indoor temp, Sa outdoor temp, SI coil temp: "562+" = +26.5 C
//   Sd  compressor frequency in Hz ("450" = 54), 0 = idle
//   SG  fan setting; distinguishes quiet, which G1 reports as auto

#include <cstddef>
#include <cstdint>
#include <optional>

#include "ac/AcState.h"

namespace daibee {

struct S21Frame {
    static constexpr size_t kMaxPayload = 32;
    char    cmd[2]               = {0, 0};
    uint8_t payload[kMaxPayload] = {};
    size_t  length               = 0;

    static S21Frame make(char c0, char c1, const uint8_t *data = nullptr, size_t len = 0);
    bool is(char c0, char c1) const { return cmd[0] == c0 && cmd[1] == c1; }
};

namespace s21 {

constexpr uint8_t STX = 0x02;
constexpr uint8_t ETX = 0x03;
constexpr uint8_t ACK = 0x06;
constexpr uint8_t NAK = 0x15;

// Checksum over command and payload bytes, with the documented escape for
// values that collide with control bytes.
uint8_t checksum(const uint8_t *data, size_t len);

// --- value encodings -------------------------------------------------------

// Setpoint character <-> 0.01 degC. Returns nullopt for special values
// (0x80 "Sarara" dry, 0xC0 "Ururu" humidify) and out-of-range bytes.
std::optional<int16_t> decodeSetpoint(uint8_t b);
uint8_t                encodeSetpoint(int16_t centiDegC);

// Reversed ASCII number as used by the R/S sensor commands.
// "562+" -> 265 (tenths), "450" -> 54. Returns nullopt on malformed input.
std::optional<int> decodeReversedNumber(const uint8_t *p, size_t len);

// G9 temperature byte -> 0.01 degC.
std::optional<int16_t> decodeG9Temp(uint8_t b);

std::optional<AcMode> decodeMode(uint8_t b);
uint8_t               encodeMode(AcMode m);

std::optional<AcFan> decodeFan(uint8_t b);
uint8_t              encodeFan(AcFan f);

// --- whole frames ------------------------------------------------------------

// Codec state: remembers raw G6/G7 bytes so writes keep unrelated bits.
class Codec {
public:
    // Apply one response to the state. Returns true if the frame was understood.
    bool decode(const S21Frame &rsp, AcState &state);

    S21Frame encodeD1(const AcState &target) const;
    S21Frame encodeD5(const AcState &target) const;
    // D6/D7 need the last G6/G7 read; nullopt until it was seen.
    std::optional<S21Frame> encodeD6(const AcState &target) const;
    std::optional<S21Frame> encodeD7(const AcState &target) const;

private:
    std::optional<S21Frame> lastG6_;
    std::optional<S21Frame> lastG7_;
    bool                    haveRoomFromRH_    = false;
    bool                    haveOutdoorFromRa_ = false;
    bool                    quietFromRG_       = false;
    bool                    haveRG_            = false;
};

} // namespace s21
} // namespace daibee
