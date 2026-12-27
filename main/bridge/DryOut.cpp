#include "bridge/DryOut.h"

namespace daibee {

const char *toString(DryOut::Phase p)
{
    switch (p) {
    case DryOut::Phase::Idle:      return "idle";
    case DryOut::Phase::Starting:  return "starting";
    case DryOut::Phase::Running:   return "running";
    case DryOut::Phase::Finishing: return "finishing";
    case DryOut::Phase::Resuming:  return "resuming";
    }
    return "?";
}

// Cooling in the sense of "the coil gets wet". Auto counts only while the compressor
// cools (room at or above the setpoint, the same rule as the thermostat running state).
static bool cooling(const AcState &s)
{
    if (!s.online || !s.power) {
        return false;
    }
    switch (s.mode) {
    case AcMode::Cool:
    case AcMode::Dry:  return true;
    case AcMode::Auto: return s.compressorOn && !(s.roomTemp && *s.roomTemp < s.setpoint);
    default:           return false;
    }
}

// What a user can change with the remote or HA. Sensors (temperatures, compressor) differ
// all the time and are no user change.
static bool sameSettings(const AcState &a, const AcState &b)
{
    return a.power == b.power && a.mode == b.mode && a.setpoint == b.setpoint && a.fan == b.fan &&
           a.swingV == b.swingV && a.swingH == b.swingH && a.powerful == b.powerful && a.econo == b.econo;
}

static bool triggerMode(AcMode m) { return m == AcMode::Cool || m == AcMode::Dry || m == AcMode::Auto; }

void DryOut::note(const char *msg) const
{
    if (log_) {
        log_(msg);
    }
}

std::optional<AcCommand> DryOut::setEnabled(bool enabled, uint64_t nowMs)
{
    settings_.enabled = enabled;
    if (enabled) {
        return std::nullopt;
    }
    switch (phase_) {
    case Phase::Starting:
    case Phase::Running:  return finish(nowMs, "dry-out switched off, ending it");
    case Phase::Resuming: cancel("dry-out switched off"); return std::nullopt;
    default:              return std::nullopt;
    }
}

bool DryOut::setMinutes(uint16_t minutes)
{
    if (!validDryOutMinutes(minutes)) {
        return false;
    }
    settings_.minutes = minutes;
    return true;
}

void DryOut::resume(const DryOutSaved &saved)
{
    restore_ = saved;
    phase_   = Phase::Resuming;
    note("dry-out was running before the restart, resuming");
}

void DryOut::accumulate(uint64_t nowMs)
{
    if (haveLast_ && nowMs > lastMs_) {
        if (cooling(last_)) {
            coolMs_ += nowMs - lastMs_;
        }
        lastMs_ = nowMs;
    }
}

AcCommand DryOut::offAndRestore() const
{
    AcCommand cmd;
    cmd.power    = false;
    cmd.mode     = restore_.mode;
    cmd.setpoint = restore_.setpoint;
    cmd.fan      = restore_.fan;
    return cmd;
}

void DryOut::cancel(const char *why)
{
    note(why);
    phase_ = Phase::Idle;
}

std::optional<AcCommand> DryOut::finish(uint64_t nowMs, const char *why)
{
    note(why);
    phase_       = Phase::Finishing;
    phaseMs_     = nowMs;
    finishTries_ = 1;
    return offAndRestore();
}

std::optional<AcCommand> DryOut::maybeStart(const AcState &before, uint64_t nowMs)
{
    if (!settings_.enabled || !triggerMode(before.mode) || coolMs_ < kDryOutMinRunMs) {
        return std::nullopt;
    }
    restore_ = DryOutSaved{before.mode, before.setpoint, before.fan, 0};
    phase_   = Phase::Starting;
    phaseMs_ = nowMs;
    endMs_   = nowMs + uint64_t(settings_.minutes) * 60 * 1000;
    note("cooling ended, starting dry-out (fan only, low)");

    AcCommand cmd;
    cmd.power = true;
    cmd.mode  = AcMode::Fan;
    cmd.fan   = kDryOutFan;
    return cmd;
}

std::optional<AcCommand> DryOut::onState(const AcState &s, uint64_t nowMs)
{
    if (!s.online) {
        // No transitions across a link loss: we do not know what happened meanwhile.
        haveLast_ = false;
        return std::nullopt;
    }
    const bool gap = !haveLast_;
    accumulate(nowMs);

    std::optional<AcCommand> out;
    switch (phase_) {
    case Phase::Idle:
        if (!gap && last_.power && !s.power) {
            out = maybeStart(last_, nowMs);
        }
        break;

    case Phase::Starting:
        if (s.power && s.mode == AcMode::Fan) {
            runningRef_ = s; // incl. whatever the unit made of "low"
            phase_      = Phase::Running;
            note("dry-out running");
        } else if (s.power) {
            cancel("unit switched on in another mode, dry-out cancelled");
        } else if (nowMs - phaseMs_ > kDryOutStartTimeoutMs) {
            cancel("unit did not switch to fan only, dry-out cancelled");
        }
        break;

    case Phase::Running:
        if (!s.power) {
            // Remote or off timer: off means off. Restore the settings, start nothing new.
            note("unit switched off during dry-out, keeping it off");
            phase_ = Phase::Idle;
            out    = offAndRestore();
        } else if (!sameSettings(s, runningRef_)) {
            cancel("settings changed during dry-out, dry-out cancelled");
        } else if (nowMs >= endMs_) {
            out = finish(nowMs, "dry-out time is up, switching off");
        }
        break;

    case Phase::Finishing:
        if (!s.power) {
            note("dry-out finished");
            phase_ = Phase::Idle;
        } else if (!sameSettings(s, runningRef_)) {
            cancel("settings changed while ending dry-out");
        }
        break;

    case Phase::Resuming:
        if (s.power && s.mode == AcMode::Fan) {
            runningRef_ = s;
            if (restore_.remainingMin == 0) {
                out = finish(nowMs, "resumed dry-out has no time left, switching off");
            } else {
                phase_ = Phase::Running;
                endMs_ = nowMs + uint64_t(restore_.remainingMin) * 60 * 1000;
                note("dry-out resumed");
            }
        } else if (!s.power && s.mode == AcMode::Fan) {
            // Off but still set to fan only: restore the settings, keep it off.
            phase_ = Phase::Idle;
            out    = offAndRestore();
            note("unit is off after the restart, restoring its settings");
        } else {
            cancel("unit changed during the restart, dry-out dropped");
        }
        break;
    }

    if (!s.power) {
        coolMs_ = 0; // the next on-period starts from zero
    }
    last_     = s;
    haveLast_ = true;
    lastMs_   = nowMs;
    return out;
}

std::optional<AcCommand> DryOut::onTick(uint64_t nowMs)
{
    accumulate(nowMs);
    switch (phase_) {
    case Phase::Starting:
        if (nowMs - phaseMs_ > kDryOutStartTimeoutMs) {
            cancel("unit did not switch to fan only, dry-out cancelled");
        }
        return std::nullopt;

    case Phase::Running:
        // Only with the link up: otherwise finish when it is back (onState).
        if (linkUp() && nowMs >= endMs_) {
            return finish(nowMs, "dry-out time is up, switching off");
        }
        return std::nullopt;

    case Phase::Finishing:
        if (linkUp() && last_.power && nowMs - phaseMs_ >= kDryOutRetryMs) {
            if (finishTries_ >= kDryOutFinishTries) {
                cancel("unit does not switch off, giving up");
                return std::nullopt;
            }
            ++finishTries_;
            phaseMs_ = nowMs;
            note("unit still running, sending off again");
            return offAndRestore();
        }
        return std::nullopt;

    default:
        return std::nullopt;
    }
}

AcCommand DryOut::onUserCommand(const AcCommand &cmd)
{
    if (phase_ == Phase::Idle || cmd.empty()) {
        return cmd;
    }
    const bool restoreOnOff = phase_ == Phase::Starting || phase_ == Phase::Running || phase_ == Phase::Resuming;
    cancel("user command during dry-out, dry-out cancelled");
    AcCommand out = cmd;
    if (restoreOnOff && cmd.power && !*cmd.power) {
        if (!out.mode) out.mode = restore_.mode;
        if (!out.setpoint) out.setpoint = restore_.setpoint;
        if (!out.fan) out.fan = restore_.fan;
    }
    return out;
}

std::optional<DryOutSaved> DryOut::saved(uint64_t nowMs) const
{
    DryOutSaved s = restore_;
    switch (phase_) {
    case Phase::Idle:      return std::nullopt;
    case Phase::Resuming:  return restore_;
    case Phase::Finishing: s.remainingMin = 0; return s;
    case Phase::Starting:
    case Phase::Running: {
        const uint64_t leftMs  = endMs_ > nowMs ? endMs_ - nowMs : 0;
        uint64_t       leftMin = (leftMs + 59999) / 60000;
        leftMin                = (leftMin + 4) / 5 * 5;
        s.remainingMin         = static_cast<uint16_t>(leftMin);
        return s;
    }
    }
    return std::nullopt;
}

} // namespace daibee
