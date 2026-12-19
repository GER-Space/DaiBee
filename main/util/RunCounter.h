#pragma once
// Accumulates how long something has been running (e.g. the aircon for a filter
// cleaning interval). Time comes from the caller in milliseconds, so this is plain
// C++ and unit tested on the host.
//
//   set(running, now)  whenever the state may have changed
//   advance(now)       periodically, so seconds() grows while the state stays the same

#include <cstdint>

namespace daibee {

class RunCounter {
public:
    static constexpr uint64_t kMaxMs = uint64_t(UINT32_MAX) * 1000; // seconds() must fit uint32

    // Value loaded from storage, before the first set()/advance().
    void restore(uint32_t seconds) { ms_ = uint64_t(seconds) * 1000; }

    void set(bool running, uint64_t nowMs)
    {
        advance(nowMs);
        running_ = running;
    }

    void advance(uint64_t nowMs)
    {
        if (started_ && running_ && nowMs > lastMs_) {
            ms_ += nowMs - lastMs_;
            if (ms_ > kMaxMs) ms_ = kMaxMs;
        }
        if (!started_ || nowMs > lastMs_) {
            lastMs_ = nowMs;
        }
        started_ = true;
    }

    // Set the counter, e.g. 0 after the filter was cleaned. Keeps counting if running.
    void setHours(uint32_t hours, uint64_t nowMs)
    {
        advance(nowMs);
        ms_ = uint64_t(hours) * 3600 * 1000;
        if (ms_ > kMaxMs) ms_ = kMaxMs;
    }

    bool     running() const { return running_; }
    uint32_t seconds() const { return static_cast<uint32_t>(ms_ / 1000); }
    uint32_t hours() const { return seconds() / 3600; }

private:
    uint64_t ms_      = 0;
    uint64_t lastMs_  = 0;
    bool     running_ = false;
    bool     started_ = false;
};

} // namespace daibee
