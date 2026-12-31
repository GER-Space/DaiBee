#include "zigbee/DaiBeeCluster.h"

#include <cstring>

#include "bridge/DryOut.h"

namespace daibee::cluster {

static uint8_t toFanSpeed(AcFan f)
{
    switch (f) {
    case AcFan::Auto:   return static_cast<uint8_t>(FanSpeed::Auto);
    case AcFan::Quiet:  return static_cast<uint8_t>(FanSpeed::Quiet);
    case AcFan::Speed1: return static_cast<uint8_t>(FanSpeed::Speed1);
    case AcFan::Speed2: return static_cast<uint8_t>(FanSpeed::Speed2);
    case AcFan::Speed3: return static_cast<uint8_t>(FanSpeed::Speed3);
    case AcFan::Speed4: return static_cast<uint8_t>(FanSpeed::Speed4);
    case AcFan::Speed5: return static_cast<uint8_t>(FanSpeed::Speed5);
    }
    return static_cast<uint8_t>(FanSpeed::Auto);
}

static bool fromFanSpeed(uint8_t v, AcFan &out)
{
    switch (static_cast<FanSpeed>(v)) {
    case FanSpeed::Auto:   out = AcFan::Auto;   return true;
    case FanSpeed::Quiet:  out = AcFan::Quiet;  return true;
    case FanSpeed::Speed1: out = AcFan::Speed1; return true;
    case FanSpeed::Speed2: out = AcFan::Speed2; return true;
    case FanSpeed::Speed3: out = AcFan::Speed3; return true;
    case FanSpeed::Speed4: out = AcFan::Speed4; return true;
    case FanSpeed::Speed5: out = AcFan::Speed5; return true;
    }
    return false;
}

static uint8_t toSwing(bool v, bool h)
{
    Swing s = v ? (h ? Swing::Both : Swing::Vertical) : (h ? Swing::Horizontal : Swing::Off);
    return static_cast<uint8_t>(s);
}

static uint8_t toMode(const AcState &s)
{
    if (!s.power) {
        return static_cast<uint8_t>(Mode::Off);
    }
    switch (s.mode) {
    case AcMode::Auto: return static_cast<uint8_t>(Mode::Auto);
    case AcMode::Cool: return static_cast<uint8_t>(Mode::Cool);
    case AcMode::Heat: return static_cast<uint8_t>(Mode::Heat);
    case AcMode::Dry:  return static_cast<uint8_t>(Mode::Dry);
    case AcMode::Fan:  return static_cast<uint8_t>(Mode::FanOnly);
    }
    return static_cast<uint8_t>(Mode::Off);
}

Values toValues(const AcState &s)
{
    Values v{};
    v.fanSpeed            = toFanSpeed(s.fan);
    v.swing               = toSwing(s.swingV, s.swingH);
    v.powerful            = s.powerful ? 1 : 0;
    v.econo               = s.econo ? 1 : 0;
    v.mode                = toMode(s);
    v.compressorFrequency = s.compressorHz;
    v.coilTemperature     = s.coilTemp.value_or(kTempUnknown);
    v.outdoorTemperature  = s.outdoorTemp.value_or(kTempUnknown);
    v.airconConnected     = s.online ? 1 : 0;
    return v;
}

uint8_t cpuLoadPercent(uint64_t idleDelta, uint64_t totalDelta)
{
    if (totalDelta == 0) {
        return kCpuLoadUnknown;
    }
    if (idleDelta >= totalDelta) {
        return 0;
    }
    // Round to nearest: busy share = (total - idle) / total.
    return static_cast<uint8_t>(((totalDelta - idleDelta) * 100 + totalDelta / 2) / totalDelta);
}

std::optional<RunHoursWrite> runHoursWrite(uint16_t attrId, const void *value)
{
    if (!value) {
        return std::nullopt;
    }
    RunCounterId id;
    switch (attrId) {
    case attr::RunHours:        id = RunCounterId::Unit; break;
    case attr::CompressorHours: id = RunCounterId::Compressor; break;
    default:                    return std::nullopt;
    }
    uint32_t hours;
    std::memcpy(&hours, value, sizeof(hours)); // ZCL buffer, maybe unaligned
    return RunHoursWrite{id, hours};
}

WriteResult fromWrite(uint16_t attrId, const void *value, AcCommand &cmd)
{
    if (!value) {
        return WriteResult::Invalid;
    }
    const uint8_t v = *static_cast<const uint8_t *>(value);

    switch (attrId) {
    case attr::FanSpeed: {
        AcFan fan;
        if (!fromFanSpeed(v, fan)) return WriteResult::Invalid;
        cmd.fan = fan;
        return WriteResult::Command;
    }
    case attr::Swing:
        if (v > static_cast<uint8_t>(Swing::Both)) return WriteResult::Invalid;
        cmd.swingV = v == static_cast<uint8_t>(Swing::Vertical) || v == static_cast<uint8_t>(Swing::Both);
        cmd.swingH = v == static_cast<uint8_t>(Swing::Horizontal) || v == static_cast<uint8_t>(Swing::Both);
        return WriteResult::Command;
    case attr::Powerful:
        if (v > 1) return WriteResult::Invalid;
        cmd.powerful = v == 1;
        return WriteResult::Command;
    case attr::Econo:
        if (v > 1) return WriteResult::Invalid;
        cmd.econo = v == 1;
        return WriteResult::Command;
    case attr::AcModeAttr:
        switch (static_cast<Mode>(v)) {
        case Mode::Off:     cmd.power = false; return WriteResult::Command;
        case Mode::Auto:    cmd.power = true; cmd.mode = AcMode::Auto; return WriteResult::Command;
        case Mode::Cool:    cmd.power = true; cmd.mode = AcMode::Cool; return WriteResult::Command;
        case Mode::Heat:    cmd.power = true; cmd.mode = AcMode::Heat; return WriteResult::Command;
        case Mode::Dry:     cmd.power = true; cmd.mode = AcMode::Dry; return WriteResult::Command;
        case Mode::FanOnly: cmd.power = true; cmd.mode = AcMode::Fan; return WriteResult::Command;
        }
        return WriteResult::Invalid;
    default:
        return WriteResult::Ignored;
    }
}

WriteResult dryOutWrite(uint16_t attrId, const void *value, DryOutWrite &out)
{
    if (attrId != attr::DryOutEnabled && attrId != attr::DryOutMinutes && attrId != attr::SmartDryOut) {
        return WriteResult::Ignored;
    }
    if (!value) {
        return WriteResult::Invalid;
    }
    if (attrId == attr::DryOutEnabled || attrId == attr::SmartDryOut) {
        const uint8_t v = *static_cast<const uint8_t *>(value);
        if (v > 1) return WriteResult::Invalid;
        (attrId == attr::DryOutEnabled ? out.enabled : out.smart) = v == 1;
        return WriteResult::Command;
    }
    uint16_t minutes;
    std::memcpy(&minutes, value, sizeof(minutes)); // ZCL buffer, maybe unaligned
    if (!validDryOutMinutes(minutes)) return WriteResult::Invalid;
    out.minutes = minutes;
    return WriteResult::Command;
}

WriteResult selfCleanWrite(uint16_t attrId, const void *value, bool &start)
{
    if (attrId != attr::SelfClean) {
        return WriteResult::Ignored;
    }
    if (!value) {
        return WriteResult::Invalid;
    }
    const uint8_t v = *static_cast<const uint8_t *>(value);
    if (v > 1) return WriteResult::Invalid;
    start = v == 1;
    return WriteResult::Command;
}

} // namespace daibee::cluster
