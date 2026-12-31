#pragma once
// "Dry-out after cooling": after cooling, run the indoor fan for a while so the coil and
// drain pan dry and do not grow mould.
//
//   1. The unit goes from on to off (seen in the polled state, so the IR remote and the
//      unit's off timer count too) after cool or dry, or auto while the compressor was
//      cooling, for at least 5 minutes.
//   2. DaiBee switches it back on in fan only at low speed.
//   3. When the time is up, it switches the unit off and restores mode, setpoint and fan
//      speed, so the next start does not come up in fan only.
//
// Smart mode (optional, see bridge/SmartDry.h): the dry-out ends once the coil has stayed
// close to the room temperature for a while, after a minimum drying time. The dry-out
// time is then the maximum. Without coil or room temperature it runs on the timer.
//
// Any user change during a dry-out (remote or HA) cancels it. Switching off during a
// dry-out keeps the unit off (and restores the settings), it never starts a new one.
// While the aircon does not answer, nothing is triggered; a running dry-out finishes when
// the link is back. The active state is saved (see saved()/resume()) so a reboot or power
// cut cannot leave the fan running forever.
//
// Plain C++ without ESP-IDF: time comes from the caller, commands go back to the caller.
// Unit tested on the host (test/test_dryout.cpp) and against the S21 simulator.

#include <cstdint>
#include <optional>

#include "ac/AcState.h"
#include "bridge/SmartDry.h"

namespace daibee {

constexpr uint16_t kDryOutMinMinutes     = 10;
constexpr uint16_t kDryOutMaxMinutes     = 180;
constexpr uint16_t kDryOutDefaultMinutes = 60;
constexpr uint64_t kDryOutMinRunMs       = 5ULL * 60 * 1000; // cooling before a dry-out makes sense
constexpr uint64_t kDryOutStartTimeoutMs = 60ULL * 1000;     // unit must show fan only by then
constexpr uint64_t kDryOutRetryMs        = 30ULL * 1000;     // resend "off" if the unit keeps running
constexpr int      kDryOutFinishTries    = 3;
constexpr AcFan    kDryOutFan            = AcFan::Speed1;    // low

inline bool validDryOutMinutes(uint16_t m) { return m >= kDryOutMinMinutes && m <= kDryOutMaxMinutes; }

struct DryOutSettings {
    bool     enabled = false;
    uint16_t minutes = kDryOutDefaultMinutes; // with smart: the maximum
    bool     smart   = false;                 // end when the coil is dry (bridge/SmartDry.h)
};

// What a running dry-out needs after a reboot.
struct DryOutSaved {
    AcMode   mode         = AcMode::Cool; // restored when the dry-out ends
    int16_t  setpoint     = 2400;
    AcFan    fan          = AcFan::Auto;
    uint16_t remainingMin = 0;            // rounded up to 5 minutes, 0 = finish at once
    uint16_t driedMin     = 0;            // dried so far (time - remaining), for the smart minimum

    bool operator==(const DryOutSaved &) const = default;
};

class DryOut {
public:
    enum class Phase : uint8_t {
        Idle,
        Starting,  // "fan only" sent, waiting for the unit to show it
        Running,
        Finishing, // "off + restore" sent, waiting for the unit to switch off
        Resuming,  // restored after a reboot, waiting for the first aircon state
    };

    using Logger = void (*)(const char *msg);

    void setLogger(Logger logger) { log_ = logger; }

    const DryOutSettings &settings() const { return settings_; }

    // Switching off during a dry-out ends it now: returns the "off + restore" command.
    std::optional<AcCommand> setEnabled(bool enabled, uint64_t nowMs);

    // Takes effect with the next dry-out. Invalid values are ignored (returns false).
    bool setMinutes(uint16_t minutes);

    // Smart mode on/off; a running dry-out uses the new value from the next evaluation.
    void setSmart(bool smart) { settings_.smart = smart; }

    // While set (the self clean program runs), no dry-out starts. A switch-off seen
    // meanwhile is used up, it cannot start a dry-out later.
    void setInhibited(bool inhibited) { inhibited_ = inhibited; }

    // The self clean program takes over a running dry-out: it goes idle without a command
    // and returns the settings to restore. Empty when idle.
    std::optional<DryOutSaved> takeOver();

    // A dry-out was running before the reboot. Call before the first onState().
    void resume(const DryOutSaved &saved);

    // Polled aircon state (each published state). Returns a command for the aircon, if any.
    std::optional<AcCommand> onState(const AcState &s, uint64_t nowMs);

    // Periodic call (e.g. once a minute): ends a dry-out whose time is up.
    std::optional<AcCommand> onTick(uint64_t nowMs);

    // A command from the user (HA). Cancels a dry-out; returns the command to send instead
    // (switching off during a dry-out also restores mode, setpoint and fan speed).
    AcCommand onUserCommand(const AcCommand &cmd);

    Phase phase() const { return phase_; }
    bool  active() const { return phase_ != Phase::Idle; }

    // What to keep in storage now; empty when idle. Changes at most every 5 minutes while
    // a dry-out runs (remaining time rounded up), so it can be saved whenever it changes.
    std::optional<DryOutSaved> saved(uint64_t nowMs) const;

private:
    void                     accumulate(uint64_t nowMs);
    std::optional<AcCommand> maybeStart(const AcState &before, uint64_t nowMs);
    std::optional<AcCommand> checkRunning(const AcState &s, uint64_t nowMs);
    void                     startRunning(const AcState &s, uint64_t nowMs, uint16_t driedMin);
    std::optional<AcCommand> finish(uint64_t nowMs, const char *why);
    AcCommand                offAndRestore() const;
    void                     cancel(const char *why);
    void                     note(const char *msg) const;
    bool                     linkUp() const { return haveLast_ && last_.online; }

    DryOutSettings settings_;
    Logger         log_       = nullptr;
    Phase          phase_     = Phase::Idle;
    bool           inhibited_ = false;

    AcState  last_;              // last online state
    bool     haveLast_ = false;  // false until the first online state and after a link loss
    uint64_t lastMs_   = 0;
    uint64_t coolMs_   = 0;      // cooling time in the current on-period

    DryOutSaved restore_;        // mode/setpoint/fan to restore; remainingMin used by Resuming
    AcState     runningRef_;     // the unit's settings once it ran the dry-out
    uint64_t    phaseMs_    = 0; // when the current phase started / the last command was sent
    uint64_t    endMs_      = 0;
    uint64_t    dryStartMs_ = 0; // when the fan started drying here (smart minimum)
    uint64_t    driedBaseMs_ = 0; // dried before that (before a restart)
    uint16_t    durMin_     = 0; // dried + remaining minutes of this dry-out
    int         finishTries_ = 0;
    SmartDry    smart_;
};

const char *toString(DryOut::Phase p);

} // namespace daibee
