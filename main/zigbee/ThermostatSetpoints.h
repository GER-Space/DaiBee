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

} // namespace daibee
