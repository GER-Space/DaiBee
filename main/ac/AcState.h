#pragma once
// Domain model of the aircon. Knows nothing about Zigbee or S21.

#include <cstdint>
#include <optional>

namespace daibee {

enum class AcMode : uint8_t { Auto, Dry, Cool, Heat, Fan };

// Daikin fan settings: auto, quiet (night) and five fixed speeds.
enum class AcFan : uint8_t { Auto, Quiet, Speed1, Speed2, Speed3, Speed4, Speed5 };

// Temperatures are in 0.01 degC, the same unit ZCL uses.
struct AcState {
    bool    online      = false;          // false until the aircon answered at least once
    bool    power       = false;
    AcMode  mode        = AcMode::Auto;
    int16_t setpoint    = 2200;           // target temperature
    AcFan   fan         = AcFan::Auto;
    bool    swingV      = false;
    bool    swingH      = false;
    bool    powerful    = false;
    bool    econo       = false;
    std::optional<int16_t> roomTemp;      // empty until known
    std::optional<int16_t> outdoorTemp;
    std::optional<int16_t> coilTemp;      // indoor heat exchanger
    bool     compressorOn = false;        // used for running state (heating/cooling action)
    uint16_t compressorHz = 0;

    bool operator==(const AcState &) const = default;
};

// A change request. Only the fields that are set get applied.
struct AcCommand {
    std::optional<bool>    power;
    std::optional<AcMode>  mode;
    std::optional<int16_t> setpoint;
    std::optional<AcFan>   fan;
    std::optional<bool>    swingV;
    std::optional<bool>    swingH;
    std::optional<bool>    powerful;
    std::optional<bool>    econo;

    bool empty() const
    {
        return !power && !mode && !setpoint && !fan && !swingV && !swingH && !powerful && !econo;
    }

    // Apply to a state (used by the fake aircon and for optimistic updates).
    void applyTo(AcState &s) const
    {
        if (power)    s.power    = *power;
        if (mode)     s.mode     = *mode;
        if (setpoint) s.setpoint = *setpoint;
        if (fan)      s.fan      = *fan;
        if (swingV)   s.swingV   = *swingV;
        if (swingH)   s.swingH   = *swingH;
        if (powerful) s.powerful = *powerful;
        if (econo)    s.econo    = *econo;
    }
};

// What a user can change with the remote or HA. Sensors (temperatures, compressor) differ
// all the time and are no user change.
inline bool sameUserSettings(const AcState &a, const AcState &b)
{
    return a.power == b.power && a.mode == b.mode && a.setpoint == b.setpoint && a.fan == b.fan &&
           a.swingV == b.swingV && a.swingH == b.swingH && a.powerful == b.powerful && a.econo == b.econo;
}

// Daikin setpoint limits (0.01 degC) as documented for S21 ('@' .. 'X'), 0.5 degC steps.
constexpr int16_t kSetpointMin = 1800;
constexpr int16_t kSetpointMax = 3000;

inline int16_t clampSetpoint(int16_t v)
{
    if (v < kSetpointMin) v = kSetpointMin;
    if (v > kSetpointMax) v = kSetpointMax;
    return static_cast<int16_t>(((v + 25) / 50) * 50); // round to 0.5 degC
}

const char *toString(AcMode m);
const char *toString(AcFan f);

} // namespace daibee
