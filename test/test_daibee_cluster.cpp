// Host unit tests for the DaiBee cluster mapping (main/zigbee/DaiBeeCluster.*).
// The attribute values here must match custom_components/daibee/quirk.py.

#include <cstdio>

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
    testSensors();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
