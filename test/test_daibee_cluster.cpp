// Host unit tests for the DaiBee cluster mapping (main/zigbee/DaiBeeCluster.*).
// The attribute values here must match custom_components/daibee/quirk.py.

#include <cstdio>
#include <vector>

#include "util/RunCounter.h"
#include "zigbee/ThermostatSetpoints.h"
#include "bridge/SelfClean.h"
#include "zigbee/DaiBeeCluster.h"

using namespace daibee;
using namespace daibee::cluster;

static int failures = 0;
static int checks   = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        ++checks;                                                       \
        if (!(cond)) {                                                  \
            ++failures;                                                 \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

static WriteResult write(uint16_t attrId, uint8_t value, AcCommand &cmd) { return fromWrite(attrId, &value, cmd); }

static void testIds()
{
    CHECK(kClusterId == 0xFC00);
    CHECK(attr::FanSpeed == 0x0000 && attr::Swing == 0x0001 && attr::Powerful == 0x0002 && attr::Econo == 0x0003);
    CHECK(attr::AcModeAttr == 0x0004);
    CHECK(attr::CompressorFrequency == 0x0010 && attr::CoilTemperature == 0x0011);
    CHECK(attr::OutdoorTemperature == 0x0012 && attr::AirconConnected == 0x0013);
}

static void testFanSpeed()
{
    const AcFan   fans[]   = {AcFan::Auto, AcFan::Quiet, AcFan::Speed1, AcFan::Speed2,
                              AcFan::Speed3, AcFan::Speed4, AcFan::Speed5};
    const uint8_t values[] = {0, 1, 2, 3, 4, 5, 6};
    for (int i = 0; i < 7; ++i) {
        AcState s;
        s.fan = fans[i];
        CHECK(toValues(s).fanSpeed == values[i]);

        AcCommand cmd;
        CHECK(write(attr::FanSpeed, values[i], cmd) == WriteResult::Command);
        CHECK(cmd.fan && *cmd.fan == fans[i]);
        CHECK(!cmd.power && !cmd.mode && !cmd.setpoint && !cmd.swingV && !cmd.swingH && !cmd.powerful && !cmd.econo);
    }
    AcCommand cmd;
    CHECK(write(attr::FanSpeed, 7, cmd) == WriteResult::Invalid);
    CHECK(write(attr::FanSpeed, 0xFF, cmd) == WriteResult::Invalid);
    CHECK(!cmd.fan);
}

static void testSwing()
{
    struct {
        bool    v, h;
        uint8_t value;
    } const cases[] = {{false, false, 0}, {true, false, 1}, {false, true, 2}, {true, true, 3}};
    for (const auto &c : cases) {
        AcState s;
        s.swingV = c.v;
        s.swingH = c.h;
        CHECK(toValues(s).swing == c.value);

        AcCommand cmd;
        CHECK(write(attr::Swing, c.value, cmd) == WriteResult::Command);
        CHECK(cmd.swingV && *cmd.swingV == c.v);
        CHECK(cmd.swingH && *cmd.swingH == c.h);
        CHECK(!cmd.fan && !cmd.power);
    }
    AcCommand cmd;
    CHECK(write(attr::Swing, 4, cmd) == WriteResult::Invalid);
    CHECK(!cmd.swingV && !cmd.swingH);
}

static void testBooleans()
{
    AcState s;
    CHECK(toValues(s).powerful == 0 && toValues(s).econo == 0 && toValues(s).airconConnected == 0);
    s.powerful = true;
    s.econo    = true;
    s.online   = true;
    CHECK(toValues(s).powerful == 1 && toValues(s).econo == 1 && toValues(s).airconConnected == 1);

    AcCommand cmd;
    CHECK(write(attr::Powerful, 1, cmd) == WriteResult::Command && cmd.powerful && *cmd.powerful);
    CHECK(write(attr::Powerful, 0, cmd) == WriteResult::Command && cmd.powerful && !*cmd.powerful);
    CHECK(write(attr::Econo, 1, cmd) == WriteResult::Command && cmd.econo && *cmd.econo);
    CHECK(write(attr::Econo, 0, cmd) == WriteResult::Command && cmd.econo && !*cmd.econo);
    AcCommand bad;
    CHECK(write(attr::Powerful, 2, bad) == WriteResult::Invalid && !bad.powerful);
    CHECK(write(attr::Econo, 2, bad) == WriteResult::Invalid && !bad.econo);
}

static void testMode()
{
    AcState off;
    off.power = false;
    off.mode  = AcMode::Cool;
    CHECK(toValues(off).mode == 0);

    const AcMode  modes[]  = {AcMode::Auto, AcMode::Cool, AcMode::Heat, AcMode::Dry, AcMode::Fan};
    const uint8_t values[] = {1, 2, 3, 4, 5};
    for (int i = 0; i < 5; ++i) {
        AcState s;
        s.power = true;
        s.mode  = modes[i];
        CHECK(toValues(s).mode == values[i]);

        AcCommand cmd;
        CHECK(write(attr::AcModeAttr, values[i], cmd) == WriteResult::Command);
        CHECK(cmd.power && *cmd.power);
        CHECK(cmd.mode && *cmd.mode == modes[i]);
        CHECK(!cmd.fan && !cmd.setpoint);
    }
    AcCommand cmd;
    CHECK(write(attr::AcModeAttr, 0, cmd) == WriteResult::Command);
    CHECK(cmd.power && !*cmd.power);
    CHECK(!cmd.mode);
    AcCommand bad;
    CHECK(write(attr::AcModeAttr, 6, bad) == WriteResult::Invalid);
    CHECK(bad.empty());
}

static void testDiagnostics()
{
    CHECK(attr::FreeHeap == 0x0020 && attr::MinFreeHeap == 0x0021 && attr::CpuLoad == 0x0022);
    CHECK(attr::Uptime == 0x0023 && attr::ResetReasonAttr == 0x0024);
    CHECK(kCpuLoadUnknown == 0xFF);
    CHECK(static_cast<uint8_t>(ResetReason::Software) == 3 && static_cast<uint8_t>(ResetReason::Watchdog) == 5);

    CHECK(cpuLoadPercent(0, 0) == kCpuLoadUnknown);          // no time passed
    CHECK(cpuLoadPercent(1000, 1000) == 0);                  // all idle
    CHECK(cpuLoadPercent(2000, 1000) == 0);                  // idle > total (rounding between counters)
    CHECK(cpuLoadPercent(0, 1000) == 100);                   // never idle
    CHECK(cpuLoadPercent(950, 1000) == 5);
    CHECK(cpuLoadPercent(955, 1000) == 5);                   // 4.5 % rounds to 5
    CHECK(cpuLoadPercent(956, 1000) == 4);
    CHECK(cpuLoadPercent(59'000'000, 60'000'000) == 2);      // 1.67 %
    CHECK(cpuLoadPercent(1, 60'000'000) == 100);
}

static void testRunHoursWrite()
{
    CHECK(attr::RunHours == 0x0030 && attr::CompressorHours == 0x0031);

    uint32_t zero = 0, big = 1234567;
    auto w = runHoursWrite(attr::RunHours, &zero);
    CHECK(w && w->counter == RunCounterId::Unit && w->hours == 0);
    w = runHoursWrite(attr::CompressorHours, &big);
    CHECK(w && w->counter == RunCounterId::Compressor && w->hours == 1234567);
    unsigned char unaligned[5] = {0, 0x10, 0x27, 0, 0}; // 10000 at offset 1
    w = runHoursWrite(attr::RunHours, unaligned + 1);
    CHECK(w && w->hours == 10000);
    CHECK(!runHoursWrite(attr::FanSpeed, &zero));
    CHECK(!runHoursWrite(attr::Uptime, &zero));
    CHECK(!runHoursWrite(attr::RunHours, nullptr));

    // Not an aircon command: the check-value path must accept it.
    AcCommand cmd;
    CHECK(fromWrite(attr::RunHours, &zero, cmd) == WriteResult::Ignored && cmd.empty());
    CHECK(fromWrite(attr::CompressorHours, &big, cmd) == WriteResult::Ignored && cmd.empty());
}

static void testRunningConditions()
{
    AcState s;
    CHECK(!unitRunning(s) && !compressorRunning(s));
    s.online = true;
    CHECK(!unitRunning(s));
    s.power = true;
    CHECK(unitRunning(s) && !compressorRunning(s));
    s.compressorOn = true;
    CHECK(compressorRunning(s));
    s.online = false; // link lost: nothing counts
    CHECK(!unitRunning(s) && !compressorRunning(s));
}

static void testRunCounter()
{
    constexpr uint64_t H = 3600ULL * 1000;
    RunCounter c;
    c.restore(7200);
    CHECK(c.hours() == 2 && c.seconds() == 7200);

    c.advance(1000);              // first call only sets the time base
    CHECK(c.seconds() == 7200);
    c.set(true, 1000);
    c.advance(1000 + H / 2);
    CHECK(c.seconds() == 7200 + 1800);
    c.set(false, 1000 + H);       // counted up to the switch-off
    CHECK(c.seconds() == 7200 + 3600 && c.hours() == 3);
    c.advance(1000 + 5 * H);      // off: no counting
    CHECK(c.hours() == 3);
    c.set(true, 1000 + 5 * H);
    c.advance(1000 + 5 * H + 500);
    c.advance(1000 + 5 * H + 1000); // sub-second steps add up
    CHECK(c.seconds() == 7200 + 3600 + 1);
    c.advance(1000 + 4 * H);      // time going backwards is ignored
    CHECK(c.seconds() == 7200 + 3600 + 1);
    c.advance(1000 + 5 * H + 2000);
    CHECK(c.seconds() == 7200 + 3600 + 2);

    c.setHours(0, 1000 + 6 * H);  // reset after cleaning, still running
    CHECK(c.seconds() == 0 && c.running());
    c.advance(1000 + 7 * H);
    CHECK(c.hours() == 1);

    c.setHours(UINT32_MAX, 1000 + 7 * H); // clamps instead of overflowing
    CHECK(c.seconds() == UINT32_MAX);
    c.advance(1000 + 9 * H);
    CHECK(c.seconds() == UINT32_MAX);

    RunCounter fresh;             // set() before any advance()
    fresh.set(true, 5000);
    fresh.advance(6000);
    CHECK(fresh.seconds() == 1);
}

// The stack rejects heating > cooling - dead band (0). Every setpoint HA may write in the
// current mode, from 18.0 to 30.0, has to pass that check against the parked other setpoint.
static bool stackAccepts(const ZclSetpoints &stored, bool coolingWrite, int16_t value)
{
    return coolingWrite ? value >= stored.heating : value <= stored.cooling;
}

static void testZclSetpoints()
{
    AcState s;
    s.online   = true;
    s.power    = true;
    s.setpoint = 2400;

    s.mode = AcMode::Cool;
    CHECK((toZclSetpoints(s) == ZclSetpoints{1800, 2400}));
    s.mode = AcMode::Heat;
    CHECK((toZclSetpoints(s) == ZclSetpoints{2400, 3000}));
    s.mode = AcMode::Auto;
    CHECK((toZclSetpoints(s) == ZclSetpoints{2400, 2400}));
    s.mode = AcMode::Dry;
    CHECK((toZclSetpoints(s) == ZclSetpoints{2400, 2400}));
    s.mode = AcMode::Fan;
    CHECK((toZclSetpoints(s) == ZclSetpoints{2400, 2400}));
    s.mode  = AcMode::Cool;
    s.power = false; // off: nothing to park, HA does not set a temperature
    CHECK((toZclSetpoints(s) == ZclSetpoints{2400, 2400}));

    // The reported failure: cool mode at 24.0, HA writes cooling 23.5.
    s.power = true;
    for (int16_t sp = kSetpointMin; sp <= kSetpointMax; sp += 50) {
        s.setpoint = sp;
        for (int16_t w = kSetpointMin; w <= kSetpointMax; w += 50) {
            s.mode = AcMode::Cool;
            CHECK(stackAccepts(toZclSetpoints(s), true, w));
            s.mode = AcMode::Heat;
            CHECK(stackAccepts(toZclSetpoints(s), false, w));
        }
    }
    s.setpoint = 2400; // old mapping (both equal) failed exactly here
    CHECK(!stackAccepts(ZclSetpoints{2400, 2400}, true, 2350));
}

// The stack stores a written value first and then tells DaiBee (checked in the
// disassembly of esp-zigbee-lib 2.1.1). This mimics that order: `attribute` is already
// the written value when setpointFromWrite runs. 0.3.1 compared against the attribute
// and dropped every setpoint write.
struct FakeThermostat {
    ZclSetpoints attribute;
    ZclSetpoints seen;
    std::vector<int16_t> commands;

    void publish(const AcState &s) { attribute = seen = toZclSetpoints(s); }
    void write(bool cooling, int16_t v)
    {
        (cooling ? attribute.cooling : attribute.heating) = v; // stack stores first
        if (auto sp = setpointFromWrite(seen, cooling, v)) commands.push_back(*sp);
    }
};

static void testSetpointWrites()
{
    AcState s;
    s.online = s.power = true;
    s.setpoint = 2400;

    // Cool: the reported case, 24.0 -> 23.5.
    s.mode = AcMode::Cool;
    FakeThermostat t;
    t.publish(s);
    t.write(true, 2350);
    CHECK(t.commands.size() == 1 && t.commands[0] == 2350);
    t.write(true, 2350); // same value again: nothing new to do
    CHECK(t.commands.size() == 1);
    t.write(true, 2400); // and back before the aircon answered
    CHECK(t.commands.size() == 2 && t.commands[1] == 2400);

    // Heat: raising.
    s.mode = AcMode::Heat;
    t = {};
    t.publish(s);
    t.write(false, 2500);
    CHECK(t.commands.size() == 1 && t.commands[0] == 2500);

    // Auto: HA writes low (unchanged) and high (changed) together; only high counts.
    s.mode = AcMode::Auto;
    t = {};
    t.publish(s);
    t.write(false, 2400);
    t.write(true, 2500);
    CHECK(t.commands.size() == 1 && t.commands[0] == 2500);
    // Both moved down (HA keeps low <= high): both count, same result.
    t = {};
    t.publish(s);
    t.write(false, 2300);
    t.write(true, 2300);
    CHECK(t.commands.size() == 2 && t.commands[0] == 2300 && t.commands[1] == 2300);

    // Rounded to the aircon's 0.5 steps.
    s.mode = AcMode::Cool;
    t = {};
    t.publish(s);
    t.write(true, 2334);
    CHECK(t.commands.size() == 1 && t.commands[0] == 2350);
}

static void testDryOutWrites()
{
    CHECK(attr::DryOutEnabled == 0x0040 && attr::DryOutMinutes == 0x0041 && attr::DryOutActive == 0x0042);

    DryOutWrite w;
    uint8_t     on = 1, off = 0, bad = 2;
    CHECK(dryOutWrite(attr::DryOutEnabled, &on, w) == WriteResult::Command && w.enabled == true && !w.minutes);
    w = {};
    CHECK(dryOutWrite(attr::DryOutEnabled, &off, w) == WriteResult::Command && w.enabled == false);
    CHECK(dryOutWrite(attr::DryOutEnabled, &bad, w) == WriteResult::Invalid);

    for (uint16_t m : {uint16_t(10), uint16_t(60), uint16_t(180)}) {
        w = {};
        CHECK(dryOutWrite(attr::DryOutMinutes, &m, w) == WriteResult::Command && w.minutes == m && !w.enabled);
    }
    for (uint16_t m : {uint16_t(0), uint16_t(9), uint16_t(181), uint16_t(0xFFFF)}) {
        CHECK(dryOutWrite(attr::DryOutMinutes, &m, w) == WriteResult::Invalid);
    }
    unsigned char unaligned[3] = {0, 90, 0}; // 90 at offset 1
    w = {};
    CHECK(dryOutWrite(attr::DryOutMinutes, unaligned + 1, w) == WriteResult::Command && w.minutes == 90);

    CHECK(dryOutWrite(attr::DryOutActive, &on, w) == WriteResult::Ignored); // read only
    CHECK(dryOutWrite(attr::FanSpeed, &on, w) == WriteResult::Ignored);
    CHECK(dryOutWrite(attr::DryOutMinutes, nullptr, w) == WriteResult::Invalid);

    // Not aircon commands: the generic write path ignores them.
    AcCommand cmd;
    uint16_t  m = 60;
    CHECK(fromWrite(attr::DryOutEnabled, &on, cmd) == WriteResult::Ignored && cmd.empty());
    CHECK(fromWrite(attr::DryOutMinutes, &m, cmd) == WriteResult::Ignored && cmd.empty());
}

static void testSmartAndSelfCleanWrites()
{
    CHECK(attr::SmartDryOut == 0x0043 && attr::SelfClean == 0x0044 && attr::SelfCleanStatus == 0x0045);
    // Status values as the quirk's SelfCleanStatus enum.
    CHECK(uint8_t(daibee::SelfCleanStatus::Idle) == 0 && uint8_t(daibee::SelfCleanStatus::Cooling) == 1 &&
          uint8_t(daibee::SelfCleanStatus::Drying) == 2);

    uint8_t     on = 1, off = 0, bad = 2;
    DryOutWrite w;
    CHECK(dryOutWrite(attr::SmartDryOut, &on, w) == WriteResult::Command && w.smart == true && !w.enabled &&
          !w.minutes);
    w = {};
    CHECK(dryOutWrite(attr::SmartDryOut, &off, w) == WriteResult::Command && w.smart == false && !w.enabled);
    CHECK(dryOutWrite(attr::SmartDryOut, &bad, w) == WriteResult::Invalid);
    w = {};
    CHECK(dryOutWrite(attr::DryOutEnabled, &on, w) == WriteResult::Command && !w.smart);

    bool start = false;
    CHECK(selfCleanWrite(attr::SelfClean, &on, start) == WriteResult::Command && start);
    CHECK(selfCleanWrite(attr::SelfClean, &off, start) == WriteResult::Command && !start);
    CHECK(selfCleanWrite(attr::SelfClean, &bad, start) == WriteResult::Invalid);
    CHECK(selfCleanWrite(attr::SelfClean, nullptr, start) == WriteResult::Invalid);
    CHECK(selfCleanWrite(attr::SelfCleanStatus, &on, start) == WriteResult::Ignored); // read only
    CHECK(selfCleanWrite(attr::DryOutEnabled, &on, start) == WriteResult::Ignored);
    CHECK(dryOutWrite(attr::SelfClean, &on, w) == WriteResult::Ignored);
    CHECK(dryOutWrite(attr::SelfCleanStatus, &on, w) == WriteResult::Ignored);

    // Not aircon commands either.
    AcCommand cmd;
    CHECK(fromWrite(attr::SmartDryOut, &on, cmd) == WriteResult::Ignored && cmd.empty());
    CHECK(fromWrite(attr::SelfClean, &on, cmd) == WriteResult::Ignored && cmd.empty());
    CHECK(fromWrite(attr::SelfCleanStatus, &on, cmd) == WriteResult::Ignored && cmd.empty());
}

static void testSensors()
{
    AcState s;
    CHECK(toValues(s).compressorFrequency == 0);
    CHECK(toValues(s).coilTemperature == kTempUnknown);
    CHECK(toValues(s).outdoorTemperature == kTempUnknown);
    CHECK(kTempUnknown == -32768);

    s.compressorHz = 54;
    s.coilTemp     = 1200;
    s.outdoorTemp  = -550;
    CHECK(toValues(s).compressorFrequency == 54);
    CHECK(toValues(s).coilTemperature == 1200);
    CHECK(toValues(s).outdoorTemperature == -550);

    // Read-only attributes are not commands.
    AcCommand cmd;
    CHECK(write(attr::CompressorFrequency, 1, cmd) == WriteResult::Ignored);
    CHECK(write(attr::CoilTemperature, 1, cmd) == WriteResult::Ignored);
    CHECK(write(attr::OutdoorTemperature, 1, cmd) == WriteResult::Ignored);
    CHECK(write(attr::AirconConnected, 1, cmd) == WriteResult::Ignored);
    CHECK(write(0x1234, 1, cmd) == WriteResult::Ignored);
    CHECK(cmd.empty());
    CHECK(fromWrite(attr::FanSpeed, nullptr, cmd) == WriteResult::Invalid);
}

int main()
{
    testIds();
    testFanSpeed();
    testSwing();
    testBooleans();
    testMode();
    testDiagnostics();
    testRunHoursWrite();
    testRunningConditions();
    testRunCounter();
    testZclSetpoints();
    testSetpointWrites();
    testDryOutWrites();
    testSmartAndSelfCleanWrites();
    testSensors();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
