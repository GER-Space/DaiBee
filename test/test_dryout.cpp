// Host unit tests for the dry-out logic (main/bridge/DryOut.*).

#include <cstdio>

#include "bridge/DryOut.h"

using namespace daibee;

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

constexpr uint64_t MIN = 60 * 1000;

static AcState unit(bool power, AcMode mode, AcFan fan = AcFan::Speed3, int16_t sp = 2350)
{
    AcState s;
    s.online   = true;
    s.power    = power;
    s.mode     = mode;
    s.fan      = fan;
    s.setpoint = sp;
    s.roomTemp = 2700;
    return s;
}

static AcCommand cmd(std::optional<bool> power, std::optional<AcMode> mode = std::nullopt)
{
    AcCommand c;
    c.power = power;
    c.mode  = mode;
    return c;
}

static AcState offline()
{
    AcState s;
    s.online = false;
    return s;
}

static bool isStart(const std::optional<AcCommand> &c)
{
    return c && c->power == true && c->mode == AcMode::Fan && c->fan == kDryOutFan && !c->setpoint;
}

static bool isFinish(const std::optional<AcCommand> &c, AcMode mode = AcMode::Cool, AcFan fan = AcFan::Speed3,
                     int16_t sp = 2350)
{
    return c && c->power == false && c->mode == mode && c->fan == fan && c->setpoint == sp;
}

// An enabled dry-out (60 min) that cooled from t=0 to t=10 min and was switched off.
static DryOut startedDryOut()
{
    DryOut d;
    d.setEnabled(true, 0);
    d.onState(unit(true, AcMode::Cool), 0);
    auto c = d.onState(unit(false, AcMode::Cool), 10 * MIN);
    CHECK(isStart(c));
    return d;
}

static void testHappyPath()
{
    DryOut d = startedDryOut();
    CHECK(d.phase() == DryOut::Phase::Starting && d.active());
    // The off state may be published again before the unit takes the command.
    CHECK(!d.onState(unit(false, AcMode::Cool), 10 * MIN + 1000));
    CHECK(!d.onState(unit(true, AcMode::Fan, kDryOutFan), 10 * MIN + 3000));
    CHECK(d.phase() == DryOut::Phase::Running);
    CHECK(!d.onTick(40 * MIN));
    CHECK(!d.onState(unit(true, AcMode::Fan, kDryOutFan), 69 * MIN)); // same state, time not up
    auto c = d.onTick(70 * MIN);                                       // 60 min after the trigger
    CHECK(isFinish(c));
    CHECK(d.phase() == DryOut::Phase::Finishing && d.active());
    // Unit off with the restored settings: done, and no new dry-out from this "off".
    CHECK(!d.onState(unit(false, AcMode::Cool), 70 * MIN + 3000));
    CHECK(d.phase() == DryOut::Phase::Idle && !d.active());
    CHECK(!d.onState(unit(false, AcMode::Cool), 75 * MIN));
    CHECK(!d.onTick(80 * MIN));
}

static void testTriggerConditions()
{
    // Disabled: nothing.
    {
        DryOut d;
        d.onState(unit(true, AcMode::Cool), 0);
        CHECK(!d.onState(unit(false, AcMode::Cool), 30 * MIN));
        CHECK(!d.active());
    }
    // Minimum run time: 4:59 no, 5:00 yes.
    for (uint64_t runMs : {5 * MIN - 1000, 5 * MIN}) {
        DryOut d;
        d.setEnabled(true, 0);
        d.onState(unit(true, AcMode::Cool), 0);
        auto c = d.onState(unit(false, AcMode::Cool), runMs);
        CHECK(isStart(c) == (runMs >= 5 * MIN));
    }
    // Run time measured with ticks in between (states only on change).
    {
        DryOut d;
        d.setEnabled(true, 0);
        d.onState(unit(true, AcMode::Cool), 0);
        for (uint64_t t = 1; t <= 6; ++t) CHECK(!d.onTick(t * MIN));
        CHECK(isStart(d.onState(unit(false, AcMode::Cool), 6 * MIN + 1)));
    }
    // Modes: cool and dry yes, heat and fan no.
    struct {
        AcMode mode;
        bool   expect;
    } const modes[] = {{AcMode::Cool, true}, {AcMode::Dry, true}, {AcMode::Heat, false}, {AcMode::Fan, false}};
    for (auto m : modes) {
        DryOut d;
        d.setEnabled(true, 0);
        d.onState(unit(true, m.mode), 0);
        auto c = d.onState(unit(false, m.mode), 30 * MIN);
        CHECK(isStart(c) == m.expect);
        if (m.expect) CHECK(isFinish(d.onUserCommand(cmd(false)), m.mode));
    }
    // Auto: only while the compressor cooled (room at or above the setpoint).
    {
        DryOut  d;
        AcState cool = unit(true, AcMode::Auto);
        cool.compressorOn = true; // room 27.0 > setpoint 23.5
        d.setEnabled(true, 0);
        d.onState(cool, 0);
        CHECK(isStart(d.onState(unit(false, AcMode::Auto), 6 * MIN)));
    }
    {
        DryOut  d;
        AcState heat = unit(true, AcMode::Auto);
        heat.compressorOn = true;
        heat.roomTemp     = 1900; // below the setpoint: heating
        d.setEnabled(true, 0);
        d.onState(heat, 0);
        CHECK(!d.onState(unit(false, AcMode::Auto), 30 * MIN));
    }
    {
        DryOut  d;
        AcState idle = unit(true, AcMode::Auto); // compressor off
        d.setEnabled(true, 0);
        d.onState(idle, 0);
        CHECK(!d.onState(unit(false, AcMode::Auto), 30 * MIN));
    }
    // Auto: 3 min cooling + 10 min compressor idle is not enough.
    {
        DryOut  d;
        AcState cool = unit(true, AcMode::Auto);
        cool.compressorOn = true;
        d.setEnabled(true, 0);
        d.onState(cool, 0);
        d.onState(unit(true, AcMode::Auto), 3 * MIN);
        CHECK(!d.onState(unit(false, AcMode::Auto), 13 * MIN));
    }
    // Cooled, then switched to heat before switching off: no dry-out.
    {
        DryOut d;
        d.setEnabled(true, 0);
        d.onState(unit(true, AcMode::Cool), 0);
        d.onState(unit(true, AcMode::Heat), 20 * MIN);
        CHECK(!d.onState(unit(false, AcMode::Heat), 30 * MIN));
    }
    // A new on-period starts from zero.
    {
        DryOut d;
        d.setEnabled(true, 0);
        d.onState(unit(true, AcMode::Heat), 0);
        d.onState(unit(false, AcMode::Heat), 30 * MIN);
        d.onState(unit(true, AcMode::Cool), 40 * MIN);
        CHECK(!d.onState(unit(false, AcMode::Cool), 43 * MIN));
    }
    // Cooling time from an earlier on-period does not carry over.
    {
        DryOut d;
        d.onState(unit(true, AcMode::Cool), 0);
        d.onState(unit(false, AcMode::Cool), 30 * MIN); // feature still off
        d.setEnabled(true, 31 * MIN);
        d.onState(unit(true, AcMode::Cool), 40 * MIN);
        CHECK(!d.onState(unit(false, AcMode::Cool), 43 * MIN));
    }
    // The first state after boot can't be a transition.
    {
        DryOut d;
        d.setEnabled(true, 0);
        CHECK(!d.onState(unit(false, AcMode::Cool), 30 * MIN));
    }
}

static void testUserChanges()
{
    // Remote off during the dry-out: stays off, settings restored, no new dry-out.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        auto c = d.onState(unit(false, AcMode::Fan, kDryOutFan), 20 * MIN);
        CHECK(isFinish(c));
        CHECK(!d.active());
        CHECK(!d.onState(unit(false, AcMode::Cool), 20 * MIN + 3000));
        CHECK(!d.onTick(90 * MIN));
    }
    // Remote changes the mode: cancelled, no command; the new cooling run counts on its own.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        CHECK(!d.onState(unit(true, AcMode::Cool), 15 * MIN));
        CHECK(!d.active());
        CHECK(!d.onTick(80 * MIN)); // no finish later
        CHECK(isStart(d.onState(unit(false, AcMode::Cool), 81 * MIN)));
    }
    // Remote changes the fan speed: cancelled.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        CHECK(!d.onState(unit(true, AcMode::Fan, AcFan::Speed5), 15 * MIN));
        CHECK(!d.active());
    }
    // Other remote changes (setpoint, swing, powerful, econo) cancel too; sensor changes don't.
    for (int change = 0; change < 4; ++change) {
        DryOut  d = startedDryOut();
        AcState s = unit(true, AcMode::Fan, kDryOutFan);
        d.onState(s, 11 * MIN);
        AcState noise = s;
        noise.roomTemp     = 2550;
        noise.coilTemp     = 1400;
        noise.compressorOn = true;
        noise.compressorHz = 30;
        CHECK(!d.onState(noise, 12 * MIN));
        CHECK(d.phase() == DryOut::Phase::Running);
        AcState changed = noise;
        if (change == 0) changed.setpoint = 2500;
        if (change == 1) changed.swingV = true;
        if (change == 2) changed.powerful = true;
        if (change == 3) changed.econo = true;
        CHECK(!d.onState(changed, 13 * MIN));
        CHECK(!d.active());
    }
    // HA off during the dry-out: the command also restores the settings.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        AcCommand c = d.onUserCommand(cmd(false));
        CHECK(isFinish(c));
        CHECK(!d.active());
        d.onState(unit(false, AcMode::Fan, kDryOutFan), 12 * MIN); // before the unit took it
        CHECK(!d.onState(unit(false, AcMode::Cool), 12 * MIN + 3000));
        CHECK(!d.active());
    }
    // HA off while starting (unit not yet in fan only) restores too.
    {
        DryOut    d = startedDryOut();
        AcCommand c = d.onUserCommand(cmd(false));
        CHECK(isFinish(c) && !d.active());
    }
    // HA off with an explicit mode keeps the user's mode.
    {
        DryOut    d = startedDryOut();
        AcCommand c = d.onUserCommand(cmd(false, AcMode::Heat));
        CHECK(c.mode == AcMode::Heat && c.setpoint == 2350 && !d.active());
    }
    // HA switches to cool: passed on unchanged, dry-out cancelled.
    {
        DryOut    d = startedDryOut();
        AcCommand c = d.onUserCommand(cmd(true, AcMode::Cool));
        CHECK(c.power == true && c.mode == AcMode::Cool && !c.fan && !c.setpoint && !d.active());
    }
    // Commands while idle are untouched.
    {
        DryOut d;
        d.setEnabled(true, 0);
        AcCommand c = d.onUserCommand(cmd(false));
        CHECK(c.power == false && !c.mode && !c.fan && !c.setpoint);
    }
    // Remote switches back to cool before the unit took "fan only".
    {
        DryOut d = startedDryOut();
        CHECK(!d.onState(unit(true, AcMode::Cool), 10 * MIN + 2000));
        CHECK(!d.active());
    }
}

static void testStartAndFinishEdgeCases()
{
    // The unit never shows fan only: cancelled after the timeout.
    {
        DryOut d = startedDryOut();
        CHECK(!d.onTick(10 * MIN + kDryOutStartTimeoutMs));
        CHECK(d.active());
        CHECK(!d.onTick(10 * MIN + kDryOutStartTimeoutMs + 1));
        CHECK(!d.active());
    }
    // Same timeout when only states arrive (unit still off).
    {
        DryOut d = startedDryOut();
        CHECK(!d.onState(unit(false, AcMode::Cool), 10 * MIN + kDryOutStartTimeoutMs));
        CHECK(d.active());
        CHECK(!d.onState(unit(false, AcMode::Cool), 10 * MIN + kDryOutStartTimeoutMs + 1));
        CHECK(!d.active());
    }
    // The unit reports another fan speed in fan only: accepted as the dry-out state.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, AcFan::Auto), 10 * MIN + 3000);
        CHECK(d.phase() == DryOut::Phase::Running);
        CHECK(!d.onState(unit(true, AcMode::Fan, AcFan::Auto), 30 * MIN));
        CHECK(d.phase() == DryOut::Phase::Running);
    }
    // The unit keeps running after "off": resent every 30 s, given up after 3 tries.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        CHECK(isFinish(d.onTick(70 * MIN)));
        CHECK(!d.onTick(70 * MIN + kDryOutRetryMs - 1));
        CHECK(isFinish(d.onTick(70 * MIN + kDryOutRetryMs)));
        CHECK(isFinish(d.onTick(70 * MIN + 2 * kDryOutRetryMs)));
        CHECK(!d.onTick(70 * MIN + 3 * kDryOutRetryMs));
        CHECK(!d.active());
    }
    // The time-up check also runs on a state.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        CHECK(isFinish(d.onState(unit(true, AcMode::Fan, kDryOutFan), 70 * MIN)));
    }
    // Switching the feature off during the dry-out ends it now.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        CHECK(isFinish(d.setEnabled(false, 20 * MIN)));
        CHECK(d.phase() == DryOut::Phase::Finishing);
        CHECK(!d.onState(unit(false, AcMode::Cool), 20 * MIN + 3000));
        CHECK(!d.active());
    }
    // Minutes: range checked, used for the next dry-out.
    {
        DryOut d;
        CHECK(d.settings().minutes == kDryOutDefaultMinutes && !d.settings().enabled);
        CHECK(!d.setMinutes(9) && !d.setMinutes(181) && d.settings().minutes == 60);
        CHECK(d.setMinutes(10) && d.setMinutes(180) && d.setMinutes(15));
        d.setEnabled(true, 0);
        d.onState(unit(true, AcMode::Cool), 0);
        d.onState(unit(false, AcMode::Cool), 10 * MIN);
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 10 * MIN + 3000);
        CHECK(!d.onTick(24 * MIN));
        CHECK(isFinish(d.onTick(25 * MIN)));
    }
}

static void testLinkLoss()
{
    // Off seen only after a link loss: no trigger.
    {
        DryOut d;
        d.setEnabled(true, 0);
        d.onState(unit(true, AcMode::Cool), 0);
        CHECK(!d.onState(offline(), 20 * MIN));
        CHECK(!d.onState(unit(false, AcMode::Cool), 25 * MIN));
        CHECK(!d.active());
    }
    // Time up while the link is down: finish when it is back.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        CHECK(!d.onState(offline(), 60 * MIN));
        CHECK(!d.onTick(70 * MIN));
        CHECK(!d.onTick(90 * MIN));
        CHECK(d.phase() == DryOut::Phase::Running);
        CHECK(isFinish(d.onState(unit(true, AcMode::Fan, kDryOutFan), 95 * MIN)));
    }
    // Link back before the time is up: keeps running.
    {
        DryOut d = startedDryOut();
        d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
        d.onState(offline(), 20 * MIN);
        CHECK(!d.onState(unit(true, AcMode::Fan, kDryOutFan), 30 * MIN));
        CHECK(d.phase() == DryOut::Phase::Running);
        CHECK(isFinish(d.onTick(70 * MIN)));
    }
}

static void testPersistence()
{
    DryOut d;
    CHECK(!d.saved(0));
    d = startedDryOut(); // trigger at 10 min, 60 min
    auto s = d.saved(10 * MIN);
    CHECK(s && s->mode == AcMode::Cool && s->setpoint == 2350 && s->fan == AcFan::Speed3 && s->remainingMin == 60);
    d.onState(unit(true, AcMode::Fan, kDryOutFan), 11 * MIN);
    CHECK(d.saved(11 * MIN)->remainingMin == 60);  // 59 -> 60
    CHECK(d.saved(15 * MIN)->remainingMin == 55);  // exactly 55
    CHECK(d.saved(16 * MIN)->remainingMin == 55);  // 54 -> 55
    CHECK(d.saved(69 * MIN + 1)->remainingMin == 5);
    d.onTick(70 * MIN);
    CHECK(d.saved(70 * MIN)->remainingMin == 0);   // finishing
    d.onState(unit(false, AcMode::Cool), 70 * MIN + 3000);
    CHECK(!d.saved(70 * MIN + 3000));

    // Resume: unit still in fan only -> runs for the remaining time.
    {
        DryOut r;
        r.setEnabled(true, 0);
        r.resume(DryOutSaved{AcMode::Dry, 2600, AcFan::Auto, 25});
        CHECK(r.phase() == DryOut::Phase::Resuming && r.active());
        CHECK(r.saved(0) == (DryOutSaved{AcMode::Dry, 2600, AcFan::Auto, 25}));
        CHECK(!r.onState(offline(), 1000)); // still waiting for the link
        CHECK(r.phase() == DryOut::Phase::Resuming);
        CHECK(!r.onState(unit(true, AcMode::Fan, kDryOutFan), 2000));
        CHECK(r.phase() == DryOut::Phase::Running);
        CHECK(!r.onTick(2000 + 25 * MIN - 1));
        CHECK(isFinish(r.onTick(2000 + 25 * MIN), AcMode::Dry, AcFan::Auto, 2600));
    }
    // Resume after a power cut: unit off but still set to fan only -> restore, stay off.
    {
        DryOut r;
        r.resume(DryOutSaved{AcMode::Cool, 2400, AcFan::Speed2, 30});
        CHECK(isFinish(r.onState(unit(false, AcMode::Fan, kDryOutFan), 1000), AcMode::Cool, AcFan::Speed2, 2400));
        CHECK(!r.active());
        CHECK(!r.onState(unit(false, AcMode::Cool, AcFan::Speed2, 2400), 4000));
    }
    // Resume with no time left: off at once.
    {
        DryOut r;
        r.resume(DryOutSaved{AcMode::Cool, 2400, AcFan::Speed2, 0});
        CHECK(isFinish(r.onState(unit(true, AcMode::Fan, kDryOutFan), 1000), AcMode::Cool, AcFan::Speed2, 2400));
    }
    // Resume, but the unit is cooling now: dropped, nothing sent.
    {
        DryOut r;
        r.resume(DryOutSaved{AcMode::Cool, 2400, AcFan::Speed2, 30});
        CHECK(!r.onState(unit(true, AcMode::Cool), 1000));
        CHECK(!r.active());
    }
    // Resume, unit off in its normal mode: dropped, nothing sent.
    {
        DryOut r;
        r.resume(DryOutSaved{AcMode::Cool, 2400, AcFan::Speed2, 30});
        CHECK(!r.onState(unit(false, AcMode::Cool), 1000));
        CHECK(!r.active());
    }
}

int main()
{
    testHappyPath();
    testTriggerConditions();
    testUserChanges();
    testStartAndFinishEdgeCases();
    testLinkLoss();
    testPersistence();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
