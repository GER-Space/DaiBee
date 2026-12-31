#pragma once
// Self clean program, started from HA, for units without a built-in coil clean.
//
// Normal use often does not run long enough to get the coil really cold and wet, so the
// program does it on purpose; the condensate rinses the coil, then the fan dries it.
//
//   1. Remember mode, setpoint and fan speed.
//   2. Cold phase: cool at the lowest setpoint (18 C), low fan, for kSelfCleanColdMs.
//   3. Dry phase: fan only, low. Smart dry-out if switched on, else the dry-out time;
//      with smart, the dry-out time is the maximum (same rules as bridge/DryOut).
//   4. Switch off and restore mode, setpoint and fan speed.
//
// Rules:
//   - Any user change (remote or HA) cancels it, and whatever was set stays. Switching
//     off keeps the unit off and restores the settings.
//   - The dry phase runs even if "Dry-out after cooling" is switched off; the Bridge
//     keeps a normal dry-out from starting on top of it (DryOut::setInhibited).
//   - The cold phase ends on time, also when the compressor stopped because the room
//     reached 18 C, and also across a link loss (its end time keeps counting). The unit's
//     own freeze protection stays in charge of the coil.
//   - After a restart or power cut the cold phase is never resumed: if the unit is still
//     on, it goes to drying, otherwise it stays off and the settings are restored.
//
// Plain C++ without ESP-IDF: time comes from the caller, commands go back to the caller.
// Unit tested on the host (test/test_selfclean.cpp) and against the S21 simulator.

#include <cstdint>
#include <optional>

#include "ac/AcState.h"
#include "bridge/DryOut.h"
#include "bridge/SmartDry.h"

namespace daibee {

constexpr uint64_t kSelfCleanColdMs         = 60ULL * 60 * 1000; // cold phase
constexpr int16_t  kSelfCleanSetpoint       = kSetpointMin;      // 18 C
constexpr AcFan    kSelfCleanFan            = AcFan::Speed1;     // low, cold and dry phase
constexpr uint64_t kSelfCleanStartTimeoutMs = 60ULL * 1000;      // unit must follow a phase change by then

// What HA sees (cluster attribute self_clean_status).
enum class SelfCleanStatus : uint8_t { Idle = 0, Cooling = 1, Drying = 2 };

// What a running program needs after a restart.
struct SelfCleanSaved {
    bool     drying       = false;        // false: cold phase (never resumed)
    AcMode   mode         = AcMode::Cool; // restored at the end
    int16_t  setpoint     = 2400;
    AcFan    fan          = AcFan::Auto;
    uint16_t remainingMin = 0;            // dry phase: rounded up to 5 minutes
    uint16_t driedMin     = 0;            // dry phase: dried so far, for the smart minimum

    bool operator==(const SelfCleanSaved &) const = default;
};

class SelfClean {
public:
    enum class Phase : uint8_t {
        Idle,
        StartingCold, // "cool 18 C, low" sent, waiting for the unit to show it
        Cold,
        StartingDry,  // "fan only, low" sent, waiting for the unit to show it
        Drying,
        Finishing,    // "off + restore" sent, waiting for the unit to switch off
        Resuming,     // restored after a restart, waiting for the first aircon state
    };

    using Logger = void (*)(const char *msg);

    // The dry phase uses the dry-out settings (smart switch, dry-out time as maximum).
    explicit SelfClean(const DryOutSettings &dry) : dry_(dry) {}

    void setLogger(Logger logger) { log_ = logger; }

    // Start from HA. Needs the aircon connected; does nothing while running.
    // takeOver: settings of a dry-out that was running (DryOut::takeOver), restored at
    // the end instead of the current (fan only) settings.
    std::optional<AcCommand> start(uint64_t nowMs, const std::optional<DryOutSaved> &takeOver = std::nullopt);

    // Stop from HA: switch off and restore the settings.
    std::optional<AcCommand> stop(uint64_t nowMs);

    // The program was running before the restart. Call before the first onState().
    void resume(const SelfCleanSaved &saved);

    // Polled aircon state (each published state). Returns a command for the aircon, if any.
    std::optional<AcCommand> onState(const AcState &s, uint64_t nowMs);

    // Periodic call (e.g. once a minute): phase ends, smart dry check, retries.
    std::optional<AcCommand> onTick(uint64_t nowMs);

    // A command from the user (HA). Cancels the program; returns the command to send
    // instead (switching off also restores mode, setpoint and fan speed).
    AcCommand onUserCommand(const AcCommand &cmd);

    Phase           phase() const { return phase_; }
    bool            active() const { return phase_ != Phase::Idle; }
    SelfCleanStatus status() const;

    // The aircon answered since the last link loss (start() needs it).
    bool canStart() const { return linkUp() && phase_ == Phase::Idle; }

    // What to keep in storage now; empty when idle. Changes at most every 5 minutes.
    std::optional<SelfCleanSaved> saved(uint64_t nowMs) const;

private:
    std::optional<AcCommand> toDry(uint64_t nowMs, uint16_t minutes, uint16_t driedMin, const char *why);
    std::optional<AcCommand> checkDrying(const AcState &s, uint64_t nowMs);
    std::optional<AcCommand> finish(uint64_t nowMs, const char *why);
    std::optional<AcCommand> userOff(const char *why);
    AcCommand                offAndRestore() const;
    void                     cancel(const char *why);
    void                     note(const char *msg) const;
    bool                     linkUp() const { return haveLast_ && last_.online; }

    const DryOutSettings &dry_;
    Logger                log_   = nullptr;
    Phase                 phase_ = Phase::Idle;

    AcState  last_;              // last online state
    bool     haveLast_ = false;  // false until the first online state and after a link loss

    SelfCleanSaved restore_;     // settings to restore; the rest is used by Resuming
    AcState  from_;              // state before the last command: still showing it is no change
    AcState  ref_;               // the unit's settings once it followed the phase command
    uint64_t phaseMs_     = 0;   // when the last command was sent
    uint64_t coldEndMs_   = 0;
    uint64_t endMs_       = 0;   // dry phase maximum
    uint64_t dryStartMs_  = 0;
    uint64_t driedBaseMs_ = 0;   // dried before a restart
    uint16_t durMin_      = 0;   // dried + remaining minutes of the dry phase
    int      finishTries_ = 0;
    SmartDry smart_;
};

const char *toString(SelfClean::Phase p);
const char *toString(SelfCleanStatus s);

} // namespace daibee
