// Host unit tests for the S21 codec. Run: test/run_tests.sh
// Expected values come from the examples in the public S21 protocol documentation.

#include <cstdio>
#include <cstring>

#include "ac/S21Protocol.h"

using namespace daibee;
using namespace daibee::s21;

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

static S21Frame frame(const char *cmd, const char *payload)
{
    return S21Frame::make(cmd[0], cmd[1], reinterpret_cast<const uint8_t *>(payload), std::strlen(payload));
}

static bool payloadIs(const S21Frame &f, const char *expect)
{
    return f.length == std::strlen(expect) && std::memcmp(f.payload, expect, f.length) == 0;
}

static std::optional<int> num(const char *s)
{
    return decodeReversedNumber(reinterpret_cast<const uint8_t *>(s), std::strlen(s));
}

static void testNumbers()
{
    CHECK(num("562+") == 265); // SH562+ = 26.5 C
    CHECK(num("572+") == 275); // SI572+ = 27.5 C
    CHECK(num("520+") == 25);  // Sa520+ = 2.5 C
    CHECK(num("720+") == 27);
    CHECK(num("530-") == -35);
    CHECK(num("450") == 54);   // Sd450 = 54 Hz
    CHECK(num("000") == 0);
    CHECK(!num("5x2+"));
    CHECK(!num("+"));
    CHECK(!num(""));
}

static void testSetpoint()
{
    CHECK(decodeSetpoint('@') == 1800); // documented: '@' = 18.0 C
    CHECK(decodeSetpoint('X') == 3000); // documented: 'X' = 30.0 C
    CHECK(decodeSetpoint('F') == 2100);
    CHECK(!decodeSetpoint(0x80));       // Sarara dry
    CHECK(!decodeSetpoint(0xC0));       // Ururu humidify
    CHECK(encodeSetpoint(1800) == '@');
    CHECK(encodeSetpoint(3000) == 'X');
    CHECK(encodeSetpoint(2250) == 'I');
    CHECK(encodeSetpoint(1000) == '@'); // clamped
    CHECK(encodeSetpoint(3500) == 'X'); // clamped
    CHECK(encodeSetpoint(2124) == 'F'); // rounds to 21.0
    CHECK(encodeSetpoint(2126) == 'G'); // rounds to 21.5
    for (int c = 1800; c <= 3000; c += 50) {
        CHECK(decodeSetpoint(encodeSetpoint(c)) == c);
    }
}

static void testChecksum()
{
    const uint8_t f1[] = {'F', '1'};
    CHECK(checksum(f1, 2) == 0x77);
    // Sums that hit control bytes are sent as value + 2.
    const uint8_t s02[] = {0x01, 0x01};
    const uint8_t s03[] = {0x01, 0x02};
    const uint8_t s06[] = {0x03, 0x03};
    const uint8_t s15[] = {0x10, 0x05};
    const uint8_t wrap[] = {0xFF, 0x04}; // 0x103 -> 0x03
    CHECK(checksum(s02, 2) == 0x04);
    CHECK(checksum(s03, 2) == 0x05);
    CHECK(checksum(s06, 2) == 0x08);
    CHECK(checksum(s15, 2) == 0x17);
    CHECK(checksum(wrap, 2) == 0x05);
}

static void testG1()
{
    Codec   c;
    AcState s;
    CHECK(c.decode(frame("G1", "13IA"), s));
    CHECK(s.power);
    CHECK(s.mode == AcMode::Cool);
    CHECK(s.setpoint == 2250);
    CHECK(s.fan == AcFan::Auto);

    CHECK(c.decode(frame("G1", "07F4"), s)); // auto (heating read-back), fan speed 2
    CHECK(!s.power);
    CHECK(s.mode == AcMode::Auto);
    CHECK(s.fan == AcFan::Speed2);

    // Dry with special setpoint: setpoint keeps its previous value.
    s.setpoint = 2300;
    const char dry[] = {'1', '2', static_cast<char>(0x80), 'A', 0};
    CHECK(c.decode(frame("G1", dry), s));
    CHECK(s.mode == AcMode::Dry);
    CHECK(s.setpoint == 2300);

    CHECK(!c.decode(frame("G1", "13"), s)); // too short
}

static void testQuietViaRG()
{
    Codec   c;
    AcState s;
    CHECK(c.decode(frame("SG", "B"), s));
    CHECK(s.fan == AcFan::Quiet);
    CHECK(c.decode(frame("G1", "14FA"), s)); // G1 reports quiet as auto
    CHECK(s.fan == AcFan::Quiet);
    CHECK(c.decode(frame("SG", "5"), s));
    CHECK(s.fan == AcFan::Speed3);
    CHECK(c.decode(frame("G1", "14FA"), s));
    CHECK(s.fan == AcFan::Auto);
}

static void testTemperatures()
{
    Codec   c;
    AcState s;
    CHECK(c.decode(frame("SH", "562+"), s));
    CHECK(s.roomTemp == 2650);
    CHECK(c.decode(frame("Sa", "520+"), s));
    CHECK(s.outdoorTemp == 250);
    CHECK(c.decode(frame("SI", "572+"), s));
    CHECK(s.coilTemp == 2750);
    CHECK(c.decode(frame("Sa", "050-"), s));
    CHECK(s.outdoorTemp == -500);

    // G9 is ignored once RH/Ra delivered values (better resolution).
    const char g9[] = {static_cast<char>(0xAA), static_cast<char>(0x7A), 0};
    CHECK(c.decode(frame("G9", g9), s));
    CHECK(s.roomTemp == 2650);

    Codec   c2;
    AcState s2;
    CHECK(c2.decode(frame("G9", g9), s2));
    CHECK(s2.roomTemp == 2100);    // 0x80 + 2*21
    CHECK(s2.outdoorTemp == -300); // 0x80 - 2*3
}

static void testCompressor()
{
    Codec   c;
    AcState s;
    CHECK(c.decode(frame("Sd", "450"), s));
    CHECK(s.compressorOn);
    CHECK(s.compressorHz == 54);
    CHECK(c.decode(frame("Sd", "000"), s));
    CHECK(!s.compressorOn);
    // "999" means the unit has no frequency to report: state stays as it was.
    AcState fresh;
    CHECK(c.decode(frame("Sd", "999"), fresh));
    CHECK(!fresh.compressorOn);
    CHECK(fresh.compressorHz == 0);
}

static void testSwing()
{
    Codec   c;
    AcState s;
    CHECK(c.decode(frame("G5", "7?00"), s));
    CHECK(s.swingV && s.swingH);
    CHECK(c.decode(frame("G5", "1?00"), s));
    CHECK(s.swingV && !s.swingH);
    CHECK(c.decode(frame("G5", "0000"), s));
    CHECK(!s.swingV && !s.swingH);

    AcState t;
    t.swingV = true;
    t.swingH = true;
    CHECK(payloadIs(c.encodeD5(t), "7?00"));
    t.swingH = false;
    CHECK(payloadIs(c.encodeD5(t), "1?00"));
    t.swingV = false;
    t.swingH = true;
    CHECK(payloadIs(c.encodeD5(t), "2?00"));
    t.swingH = false;
    CHECK(payloadIs(c.encodeD5(t), "0000"));
}

static void testPowerfulAndEcono()
{
    Codec   c;
    AcState s;
    CHECK(!c.encodeD6(s)); // nothing read yet
    CHECK(!c.encodeD7(s));

    const char g6[] = {0x32, static_cast<char>(0xB0), 0x30, 0x34, 0}; // powerful, streamer, LED on
    CHECK(c.decode(frame("G6", g6), s));
    CHECK(s.powerful);
    s.powerful = false;
    auto d6 = c.encodeD6(s);
    CHECK(d6 && d6->is('D', '6'));
    CHECK(d6->payload[0] == 0x30);                      // powerful cleared
    CHECK(d6->payload[1] == 0xB0 && d6->payload[3] == 0x34); // other bits kept

    CHECK(c.decode(frame("G7", "0200"), s));
    CHECK(s.econo);
    s.econo = false;
    auto d7 = c.encodeD7(s);
    CHECK(d7 && payloadIs(*d7, "0000"));
    s.econo = true;
    CHECK(payloadIs(*c.encodeD7(s), "0200"));
}

static void testD1()
{
    Codec   c;
    AcState t;
    t.power    = true;
    t.mode     = AcMode::Heat;
    t.setpoint = 2100;
    t.fan      = AcFan::Speed3;
    S21Frame f = c.encodeD1(t);
    CHECK(f.is('D', '1'));
    CHECK(payloadIs(f, "14F5"));

    t.power = false;
    t.mode  = AcMode::Fan;
    t.fan   = AcFan::Quiet;
    CHECK(payloadIs(c.encodeD1(t), "06FB"));

    // Round trip: what D1 writes, G1 reads back.
    t.power    = true;
    t.mode     = AcMode::Dry;
    t.setpoint = 2450;
    t.fan      = AcFan::Speed5;
    S21Frame d = c.encodeD1(t);
    AcState  back;
    CHECK(c.decode(S21Frame::make('G', '1', d.payload, d.length), back));
    CHECK(back.power && back.mode == AcMode::Dry && back.setpoint == 2450 && back.fan == AcFan::Speed5);
}

int main()
{
    testNumbers();
    testSetpoint();
    testChecksum();
    testG1();
    testQuietViaRG();
    testTemperatures();
    testCompressor();
    testSwing();
    testPowerfulAndEcono();
    testD1();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
