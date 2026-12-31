#pragma once
// DaiBee manufacturer-specific cluster 0xFC00 (manufacturer code CONFIG_DAIBEE_MANUF_CODE).
//
// Carries what the standard Thermostat / Fan Control clusters cannot express.
// The ZHA quirk in custom_components/daibee/quirk.py turns these attributes into HA entities; keep
// both files in sync.
//
//   id      name                   type    access         values
//   0x0000  fan_speed              enum8   R/W, report    0 auto, 1 quiet, 2..6 speed 1..5
//   0x0001  swing                  enum8   R/W, report    0 off, 1 vertical, 2 horizontal, 3 both
//   0x0002  powerful               bool    R/W, report
//   0x0003  econo                  bool    R/W, report
//   0x0004  ac_mode                enum8   R/W, report    0 off, 1 auto, 2 cool, 3 heat, 4 dry, 5 fan only
//   0x0010  compressor_frequency   uint16  R, report      Hz
//   0x0011  coil_temperature       int16   R, report      0.01 C, 0x8000 = unknown
//   0x0012  outdoor_temperature    int16   R, report      0.01 C, 0x8000 = unknown
//   0x0013  aircon_connected       bool    R, report      S21 link answers
//   0x0020  free_heap              uint32  R, report      bytes
//   0x0021  min_free_heap          uint32  R, report      bytes, lowest since boot
//   0x0022  cpu_load               uint8   R, report      %, last minute; 0xFF = unknown
//   0x0023  uptime                 uint32  R, report      seconds since boot
//   0x0024  reset_reason           enum8   R, report      see ResetReason
//   0x0030  run_hours              uint32  R/W, report    hours the unit was on; write to set (0 = reset)
//   0x0031  compressor_hours       uint32  R/W, report    hours the compressor ran; write to set
//   0x0040  dry_out_enabled        bool    R/W, report    dry-out after cooling on/off (kept in NVS)
//   0x0041  dry_out_minutes        uint16  R/W, report    dry-out time, 10..180 min (kept in NVS)
//   0x0042  dry_out_active         bool    R, report      a dry-out is running
//   0x0043  smart_dry_out          bool    R/W, report    end the dry-out when the coil is dry (kept in NVS)
//   0x0044  self_clean             bool    R/W, report    write 1 to start, 0 to stop; reads 1 while running
//   0x0045  self_clean_status      enum8   R, report      0 idle, 1 cooling, 2 drying
//
// This file is plain C++ (no ESP-IDF), so the mapping is unit tested on the host.

#include <cstdint>
#include <optional>

#include "ac/AcState.h"

namespace daibee::cluster {

constexpr uint16_t kClusterId = 0xFC00;

namespace attr {
constexpr uint16_t FanSpeed            = 0x0000;
constexpr uint16_t Swing               = 0x0001;
constexpr uint16_t Powerful            = 0x0002;
constexpr uint16_t Econo               = 0x0003;
constexpr uint16_t AcModeAttr          = 0x0004;
constexpr uint16_t CompressorFrequency = 0x0010;
constexpr uint16_t CoilTemperature     = 0x0011;
constexpr uint16_t OutdoorTemperature  = 0x0012;
constexpr uint16_t AirconConnected     = 0x0013;
constexpr uint16_t FreeHeap            = 0x0020;
constexpr uint16_t MinFreeHeap         = 0x0021;
constexpr uint16_t CpuLoad             = 0x0022;
constexpr uint16_t Uptime              = 0x0023;
constexpr uint16_t ResetReasonAttr     = 0x0024;
constexpr uint16_t RunHours            = 0x0030;
constexpr uint16_t CompressorHours     = 0x0031;
constexpr uint16_t DryOutEnabled       = 0x0040;
constexpr uint16_t DryOutMinutes       = 0x0041;
constexpr uint16_t DryOutActive        = 0x0042;
constexpr uint16_t SmartDryOut         = 0x0043;
constexpr uint16_t SelfClean           = 0x0044;
constexpr uint16_t SelfCleanStatus     = 0x0045;
} // namespace attr

enum class FanSpeed : uint8_t { Auto = 0, Quiet = 1, Speed1 = 2, Speed2 = 3, Speed3 = 4, Speed4 = 5, Speed5 = 6 };
enum class Swing : uint8_t { Off = 0, Vertical = 1, Horizontal = 2, Both = 3 };
// Power and mode in one value, so HA can select dry and fan only (ZHA's climate entity cannot).
enum class Mode : uint8_t { Off = 0, Auto = 1, Cool = 2, Heat = 3, Dry = 4, FanOnly = 5 };

constexpr int16_t kTempUnknown = static_cast<int16_t>(0x8000);
constexpr uint8_t kCpuLoadUnknown = 0xFF;

// Why the board last started (simplified from esp_reset_reason_t).
enum class ResetReason : uint8_t {
    Unknown  = 0,
    PowerOn  = 1,
    External = 2, // reset pin / RESET button
    Software = 3, // esp_restart: OTA update, factory reset
    Crash    = 4, // panic, exception, CPU lockup
    Watchdog = 5, // interrupt, task or other watchdog
    Brownout = 6, // supply voltage dropped
    Other    = 7,
};

// Board health, sampled periodically (util/Diagnostics).
struct Diagnostics {
    uint32_t freeHeap;
    uint32_t minFreeHeap;
    uint8_t  cpuLoad;
    uint32_t uptimeS;
    uint8_t  resetReason;
};

// CPU load in percent from the idle task's share of a time window.
uint8_t cpuLoadPercent(uint64_t idleDelta, uint64_t totalDelta);

// Running-hours counters (util/RunHours), kept by the board across restarts.
enum class RunCounterId : uint8_t { Unit, Compressor };

// The unit counts while it is switched on (the indoor fan runs: that is what clogs the
// filter), the compressor while it runs. Nothing counts while the aircon does not answer.
inline bool unitRunning(const AcState &s) { return s.online && s.power; }
inline bool compressorRunning(const AcState &s) { return s.online && s.compressorOn; }

struct RunHoursWrite {
    RunCounterId counter;
    uint32_t     hours;
};

// A write to run_hours / compressor_hours (value points to a uint32). Empty for other attributes.
std::optional<RunHoursWrite> runHoursWrite(uint16_t attrId, const void *value);

// Attribute values for one AcState, in ZCL representation (bool = uint8_t 0/1).
struct Values {
    uint8_t  fanSpeed;
    uint8_t  swing;
    uint8_t  powerful;
    uint8_t  econo;
    uint8_t  mode;
    uint16_t compressorFrequency;
    int16_t  coilTemperature;
    int16_t  outdoorTemperature;
    uint8_t  airconConnected;
};

Values toValues(const AcState &s);

enum class WriteResult {
    Command,  // cmd was filled, send it to the aircon
    Invalid,  // value out of range: reject the write
    Ignored,  // not a writable DaiBee attribute
};

// A write from the coordinator. value points to the ZCL value (uint8_t for enum8/bool).
WriteResult fromWrite(uint16_t attrId, const void *value, AcCommand &cmd);

// A write to the dry-out settings (bridge/DryOut). Only the written field is set.
struct DryOutWrite {
    std::optional<bool>     enabled;
    std::optional<uint16_t> minutes;
    std::optional<bool>     smart;
};

// Command: `out` was filled. Invalid: out of range (reject the write). Ignored: other attribute.
WriteResult dryOutWrite(uint16_t attrId, const void *value, DryOutWrite &out);

// A write to self_clean (bridge/SelfClean): start = true to start, false to stop.
// Command: `start` was set. Invalid: not 0/1. Ignored: other attribute.
WriteResult selfCleanWrite(uint16_t attrId, const void *value, bool &start);

} // namespace daibee::cluster
