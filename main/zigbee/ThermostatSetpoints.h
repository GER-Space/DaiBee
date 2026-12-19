#pragma once
// Daikin has one setpoint, the ZCL Thermostat cluster two (heating and cooling).
// The stack rejects a write with INVALID_VALUE when it breaks
//   OccupiedHeatingSetpoint <= OccupiedCoolingSetpoint - MinSetpointDeadBand
// (checked before DaiBee sees the write). With both setpoints at the Daikin value,
// lowering the temperature in cool mode or raising it in heat mode would always
// fail. So the setpoint the current mode does not use is parked at the limit:
//
//   cool        heating = 18.0 (min), cooling = setpoint
//   heat        heating = setpoint,   cooling = 30.0 (max)
//   otherwise   both = setpoint (auto: HA shows one value as low and high)
//
// Plain C++, unit tested on the host.

#include <cstdint>
#include <optional>

#include "ac/AcState.h"

namespace daibee {

struct ZclSetpoints {
    int16_t heating;
    int16_t cooling;

    bool operator==(const ZclSetpoints &) const = default;
};

inline ZclSetpoints toZclSetpoints(const AcState &s)
{
    if (s.power && s.mode == AcMode::Cool) {
        return {kSetpointMin, s.setpoint};
    }
    if (s.power && s.mode == AcMode::Heat) {
        return {s.setpoint, kSetpointMax};
    }
    return {s.setpoint, s.setpoint};
}

// A setpoint write from ZHA. `seen` is what DaiBee last put into (or accepted for) the two
// attributes; it is updated here. Returns the setpoint for the aircon, or nothing when the
// write does not change the value: in auto (heat_cool) HA writes low and high together and
// only the changed one is meant.
//
// Do not compare with the attribute itself: the stack stores the written value before it
// tells DaiBee about the write, so the attribute always equals the written value.
inline std::optional<int16_t> setpointFromWrite(ZclSetpoints &seen, bool cooling, int16_t written)
{
    int16_t &slot = cooling ? seen.cooling : seen.heating;
    if (slot == written) {
        return std::nullopt;
    }
    slot = written;
    return clampSetpoint(written);
}

} // namespace daibee
