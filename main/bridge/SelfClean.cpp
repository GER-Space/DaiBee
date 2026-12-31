#include "bridge/SelfClean.h"

namespace daibee {

const char *toString(SelfClean::Phase p)
{
    switch (p) {
    case SelfClean::Phase::Idle:         return "idle";
    case SelfClean::Phase::StartingCold: return "starting_cold";
    case SelfClean::Phase::Cold:         return "cold";
    case SelfClean::Phase::StartingDry:  return "starting_dry";
    case SelfClean::Phase::Drying:       return "drying";
    case SelfClean::Phase::Finishing:    return "finishing";
    case SelfClean::Phase::Resuming:     return "resuming";
    }
    return "?";
}

const char *toString(SelfCleanStatus s)
{
    switch (s) {
    case SelfCleanStatus::Idle:    return "idle";
    case SelfCleanStatus::Cooling: return "cooling";
    case SelfCleanStatus::Drying:  return "drying";
    }
    return "?";
}

// The unit shows exactly what the cold phase asked for (it may already have been set so).
static bool isColdTarget(const AcState &s)
{
    return s.power && s.mode == AcMode::Cool && s.setpoint == kSelfCleanSetpoint && s.fan == kSelfCleanFan;
}

void SelfClean::note(const char *msg) const
{
    if (log_) {
        log_(msg);
    }
}

SelfCleanStatus SelfClean::status() const
{
    switch (phase_) {
    case Phase::Idle:         return SelfCleanStatus::Idle;
    case Phase::StartingCold:
    case Phase::Cold:         return SelfCleanStatus::Cooling;
    default:                  return SelfCleanStatus::Drying;
    }
}

AcCommand SelfClean::offAndRestore() const
{
    AcCommand cmd;
    cmd.power    = false;
    cmd.mode     = restore_.mode;
    cmd.setpoint = restore_.setpoint;
    cmd.fan      = restore_.fan;
    return cmd;
}

void SelfClean::cancel(const char *why)
{
    note(why);
    phase_ = Phase::Idle;
}

std::optional<AcCommand> SelfClean::userOff(const char *why)
{
    // Off means off: restore the settings, keep it off.
    note(why);
    phase_ = Phase::Idle;
    return offAndRestore();
}

std::optional<AcCommand> SelfClean::finish(uint64_t nowMs, const char *why)
{
    note(why);
    phase_       = Phase::Finishing;
    phaseMs_     = nowMs;
    finishTries_ = 1;
    ref_         = last_;
    return offAndRestore();
}

std::optional<AcCommand> SelfClean::start(uint64_t nowMs, const std::optional<DryOutSaved> &takeOver)
{
    if (phase_ != Phase::Idle) {
        return std::nullopt;
    }
    if (!linkUp()) {
        note("aircon not connected, self clean not started");
        return std::nullopt;
    }
    if (takeOver) {
        restore_ = SelfCleanSaved{false, takeOver->mode, takeOver->setpoint, takeOver->fan, 0, 0};
    } else {
        restore_ = SelfCleanSaved{false, last_.mode, last_.setpoint, last_.fan, 0, 0};
    }
    from_      = last_;
    phase_     = Phase::StartingCold;
    phaseMs_   = nowMs;
    coldEndMs_ = nowMs + kSelfCleanColdMs;
    note("self clean started: cooling at 18 C, low fan");

    AcCommand cmd;
    cmd.power    = true;
    cmd.mode     = AcMode::Cool;
    cmd.setpoint = kSelfCleanSetpoint;
    cmd.fan      = kSelfCleanFan;
    return cmd;
}

std::optional<AcCommand> SelfClean::stop(uint64_t nowMs)
{
    switch (phase_) {
    case Phase::StartingCold:
    case Phase::Cold:
    case Phase::StartingDry:
    case Phase::Drying:   return finish(nowMs, "self clean stopped, switching off");
    case Phase::Resuming:
        // No state seen yet: send off + restore and forget it.
        phase_ = Phase::Idle;
        note("self clean stopped after the restart, switching off");
        return offAndRestore();
    default:              return std::nullopt;
    }
}

void SelfClean::resume(const SelfCleanSaved &saved)
{
    restore_ = saved;
    phase_   = Phase::Resuming;
    note(saved.drying ? "self clean was drying before the restart" : "self clean was cooling before the restart");
}

std::optional<AcCommand> SelfClean::toDry(uint64_t nowMs, uint16_t minutes, uint16_t driedMin, const char *why)
{
    note(why);
    from_        = last_;
    phase_       = Phase::StartingDry;
    phaseMs_     = nowMs;
    durMin_      = static_cast<uint16_t>(driedMin + minutes);
    driedBaseMs_ = uint64_t(driedMin) * 60 * 1000;
    endMs_       = nowMs + uint64_t(minutes) * 60 * 1000; // counts from the command, like the dry-out

    AcCommand cmd;
    cmd.power = true;
    cmd.mode  = AcMode::Fan;
    cmd.fan   = kSelfCleanFan;
    return cmd;
}

std::optional<AcCommand> SelfClean::checkDrying(const AcState &s, uint64_t nowMs)
{
    if (nowMs >= endMs_) {
        return finish(nowMs, "self clean dry phase time is up, switching off");
    }
    if (dry_.smart && smart_.done(s, nowMs, driedBaseMs_ + (nowMs - dryStartMs_))) {
        return finish(nowMs, "coil is dry, self clean done, switching off");
    }
    return std::nullopt;
}

std::optional<AcCommand> SelfClean::onState(const AcState &s, uint64_t nowMs)
{
    if (!s.online) {
        haveLast_ = false;
        smart_.reset(); // the coil must settle again once the link is back
        return std::nullopt;
    }
    last_     = s;
    haveLast_ = true;

    switch (phase_) {
    case Phase::Idle:
        return std::nullopt;

    case Phase::StartingCold:
        if (s.power && s.mode == AcMode::Cool && (!sameUserSettings(s, from_) || isColdTarget(s))) {
            ref_   = s; // incl. whatever the unit made of 18 C and low
            phase_ = Phase::Cold;
            note("self clean cold phase running");
        } else if (sameUserSettings(s, from_)) {
            // The unit has not taken the command yet.
            if (nowMs - phaseMs_ > kSelfCleanStartTimeoutMs) {
                cancel("unit did not start cooling, self clean cancelled");
            }
        } else if (!s.power) {
            return userOff("unit switched off, self clean cancelled, keeping it off");
        } else {
            cancel("unit switched to another mode, self clean cancelled");
        }
        return std::nullopt;

    case Phase::Cold:
        if (!s.power) {
            return userOff("unit switched off during self clean, keeping it off");
        }
        if (!sameUserSettings(s, ref_)) {
            cancel("settings changed during self clean, self clean cancelled");
            return std::nullopt;
        }
        // On time also if the compressor stopped (room at 18 C) or the link was down.
        if (nowMs >= coldEndMs_) {
            return toDry(nowMs, dry_.minutes, 0, "self clean cold phase done, drying (fan only, low)");
        }
        return std::nullopt;

    case Phase::StartingDry:
        if (s.power && s.mode == AcMode::Fan) {
            ref_        = s;
            phase_      = Phase::Drying;
            dryStartMs_ = nowMs;
            smart_.reset();
            note("self clean dry phase running");
            return checkDrying(s, nowMs); // starts the settle time if the coil is already dry
        } else if (s.power && sameUserSettings(s, from_)) {
            // Straight from cool to fan only: the next poll may still show cool.
            if (nowMs - phaseMs_ > kSelfCleanStartTimeoutMs) {
                return finish(nowMs, "unit did not switch to fan only, switching off");
            }
        } else if (!s.power) {
            return userOff("unit switched off during self clean, keeping it off");
        } else {
            cancel("settings changed during self clean, self clean cancelled");
        }
        return std::nullopt;

    case Phase::Drying:
        if (!s.power) {
            return userOff("unit switched off during self clean, keeping it off");
        }
        if (!sameUserSettings(s, ref_)) {
            cancel("settings changed during self clean, self clean cancelled");
            return std::nullopt;
        }
        return checkDrying(s, nowMs);

    case Phase::Finishing:
        if (!s.power) {
            note("self clean finished");
            phase_ = Phase::Idle;
        } else if (!sameUserSettings(s, ref_)) {
            cancel("settings changed while ending self clean");
        }
        return std::nullopt;

    case Phase::Resuming: {
        // The cold phase is never resumed. Still on in our fan only or cold setting: dry.
        const uint16_t left  = restore_.drying ? restore_.remainingMin : dry_.minutes;
        const uint16_t dried = restore_.drying ? restore_.driedMin : 0;
        const bool     ours  = (s.power && s.mode == AcMode::Fan && restore_.drying) ||
                          (s.power && s.mode == AcMode::Cool && s.setpoint == kSelfCleanSetpoint);
        if (ours && restore_.drying && left == 0) {
            return finish(nowMs, "resumed self clean has no time left, switching off");
        }
        if (ours && s.mode == AcMode::Fan) {
            ref_         = s;
            phase_       = Phase::Drying;
            dryStartMs_  = nowMs;
            durMin_      = static_cast<uint16_t>(dried + left);
            driedBaseMs_ = uint64_t(dried) * 60 * 1000;
            endMs_       = nowMs + uint64_t(left) * 60 * 1000;
            smart_.reset();
            note("self clean dry phase resumed");
            return checkDrying(s, nowMs);
        }
        if (ours) {
            return toDry(nowMs, left, dried, "unit still cooling after the restart, self clean drying");
        }
        if (s.power) {
            cancel("unit changed during the restart, self clean dropped");
            return std::nullopt;
        }
        phase_ = Phase::Idle;
        note("unit is off after the restart, restoring its settings");
        return offAndRestore();
    }
    }
    return std::nullopt;
}

std::optional<AcCommand> SelfClean::onTick(uint64_t nowMs)
{
    switch (phase_) {
    case Phase::StartingCold:
        if (nowMs - phaseMs_ > kSelfCleanStartTimeoutMs) {
            cancel("unit did not start cooling, self clean cancelled");
        }
        return std::nullopt;

    case Phase::Cold:
        // The end time counts during a link loss too; the phase change waits for the link.
        if (linkUp() && nowMs >= coldEndMs_) {
            return toDry(nowMs, dry_.minutes, 0, "self clean cold phase done, drying (fan only, low)");
        }
        return std::nullopt;

    case Phase::StartingDry:
        if (linkUp() && nowMs - phaseMs_ > kSelfCleanStartTimeoutMs) {
            return finish(nowMs, "unit did not switch to fan only, switching off");
        }
        return std::nullopt;

    case Phase::Drying:
        // States only come when something changes: check time and coil here too.
        if (linkUp()) {
            return checkDrying(last_, nowMs);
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

AcCommand SelfClean::onUserCommand(const AcCommand &cmd)
{
    if (phase_ == Phase::Idle || cmd.empty()) {
        return cmd;
    }
    const bool restoreOnOff = phase_ != Phase::Finishing;
    cancel("user command during self clean, self clean cancelled");
    AcCommand out = cmd;
    if (restoreOnOff && cmd.power && !*cmd.power) {
        if (!out.mode) out.mode = restore_.mode;
        if (!out.setpoint) out.setpoint = restore_.setpoint;
        if (!out.fan) out.fan = restore_.fan;
    }
    return out;
}

std::optional<SelfCleanSaved> SelfClean::saved(uint64_t nowMs) const
{
    SelfCleanSaved s{false, restore_.mode, restore_.setpoint, restore_.fan, 0, 0};
    switch (phase_) {
    case Phase::Idle:         return std::nullopt;
    case Phase::Resuming:     return restore_;
    case Phase::StartingCold:
    case Phase::Cold:         return s;
    case Phase::Finishing:
        s.drying   = true;
        s.driedMin = durMin_;
        return s;
    case Phase::StartingDry:
    case Phase::Drying: {
        const uint64_t leftMs  = endMs_ > nowMs ? endMs_ - nowMs : 0;
        uint64_t       leftMin = (leftMs + 59999) / 60000;
        leftMin                = (leftMin + 4) / 5 * 5;
        s.drying               = true;
        s.remainingMin         = static_cast<uint16_t>(leftMin);
        s.driedMin             = durMin_ > s.remainingMin ? static_cast<uint16_t>(durMin_ - s.remainingMin) : 0;
        return s;
    }
    }
    return std::nullopt;
}

} // namespace daibee
