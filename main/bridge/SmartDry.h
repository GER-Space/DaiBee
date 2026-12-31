#pragma once
// Smart dry-out: decides from the coil and room temperature when drying may end.
//
// A wet coil stays near the wet-bulb temperature, which in humid air is only about
// 2-4 C below the room. So "dry" means: the coil has stayed within kSmartDryMargin of
// the room temperature (or above it) for kSmartDrySettleMs without a break, and the fan
// has dried for at least kSmartDryMinMs. The coil sensor measures one spot only (the
// drain pan and fan wheel can still be wet), hence the settle time and the minimum.
//
// The room temperature rises during drying too (25 -> 27 C, 21 -> 26 C measured), so each
// evaluation compares with the current room temperature, never with the start value.
//
// Starting values from two measured runs of Daikin's own programs (2 x FTKC25, fan only,
// cloud readings every ~10 min in whole degrees): the coil was 7 C below the room after
// ~13 min and within 1 C after ~20-25 min; "within 1 C for 10 min" gives ~30 min in total,
// the same as Daikin's automatic coil clean. Neither coil had settled after ~10 min, so
// the 15 min minimum is safe. One run each: tune with DaiBee's own coil logs.
//
// Used by the dry-out after cooling (bridge/DryOut) and the dry phase of the self clean
// program (bridge/SelfClean). Plain C++, unit tested on the host.

#include <cstdint>
#include <optional>

#include "ac/AcState.h"

namespace daibee {

constexpr int16_t  kSmartDryMargin   = 100;                     // 0.01 C: 1.0 C
constexpr uint64_t kSmartDrySettleMs = 10ULL * 60 * 1000;       // within the margin without a break
constexpr uint64_t kSmartDryMinMs    = 15ULL * 60 * 1000;       // never finish before this much drying

class SmartDry {
public:
    // Start over: drying started, the link was lost, or the board restarted.
    void reset() { since_.reset(); }

    // One evaluation, from a polled state or a periodic tick (with the last state).
    // driedMs: how long the fan has dried so far. True when drying may end now.
    // Missing coil or room temperature: never true (the caller's timer decides).
    bool done(const AcState &s, uint64_t nowMs, uint64_t driedMs)
    {
        if (!s.online || !s.coilTemp || !s.roomTemp) {
            since_.reset();
            return false;
        }
        if (int(*s.roomTemp) - int(*s.coilTemp) > kSmartDryMargin) {
            since_.reset(); // dropped back below: the settle time starts again
            return false;
        }
        if (!since_) {
            since_ = nowMs;
        }
        return nowMs - *since_ >= kSmartDrySettleMs && driedMs >= kSmartDryMinMs;
    }

    // The coil is within the margin and the settle time is running.
    bool settling() const { return since_.has_value(); }

private:
    std::optional<uint64_t> since_; // when the coil came within the margin
};

} // namespace daibee
