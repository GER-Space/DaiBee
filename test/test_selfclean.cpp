// Host unit tests for the self clean program (main/bridge/SelfClean.*), and its interplay
// with the dry-out wired like the Bridge does it.

#include <cstdio>
#include <utility>

#include "bridge/DryOut.h"
#include "bridge/SelfClean.h"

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

constexpr uint64_t MIN  = 60 * 1000;
constexpr uint64_t COLD = kSelfCleanColdMs;
using Phase             = SelfClean::Phase;

static AcState unit(bool power, AcMode mode, AcFan fan = AcFan::Speed3, int16_t sp = 2350)
{
    AcState s;
    s.online   = true;
    s.power    = power;
    s.mode     = mode;
    s.fan      = fan;
    s.setpoint = sp;
    s.roomTemp = 2500;
    return s;
}

static AcState before() { return unit(false, AcMode::Cool); }                       // off, cool 23.5, speed 3
static AcState cold() { return unit(true, AcMode::Cool, kSelfCleanFan, kSelfCleanSetpoint); }
static AcState fan(std::optional<int16_t> coil = std::nullopt, std::optional<int16_t> room = 2500)
{
    AcState s  = unit(true, AcMode::Fan, kSelfCleanFan, kSelfCleanSetpoint); // fan only keeps the setpoint
    s.coilTemp = coil;
    s.roomTemp = room;
    return s;
}

static AcState offline()
{
    AcState s;
    s.online = false;
    return s;
}

static bool isColdCmd(const std::optional<AcCommand> &c)
{
    return c && c->power == true && c->mode == AcMode::Cool && c->setpoint == kSelfCleanSetpoint &&
           c->fan == kSelfCleanFan;
}

static bool isDryCmd(const std::optional<AcCommand> &c)
{
    return c && c->power == true && c->mode == AcMode::Fan && c->fan == kSelfCleanFan && !c->setpoint;
}

static bool isFinish(const std::optional<AcCommand> &c, AcMode mode = AcMode::Cool, AcFan f = AcFan::Speed3,
                     int16_t sp = 2350)
{
    return c && c->power == false && c->mode == mode && c->fan == f && c->setpoint == sp;
}

static AcCommand cmd(std::optional<bool> power, std::optional<AcMode> mode = std::nullopt)
{
    AcCommand c;
    c.power = power;
    c.mode  = mode;
    return c;
}

// Fixture: dry-out settings (dry-out after cooling off, 60 min) and a program started at
// t=0 from an off unit, in the given phase. Times: cold phase 0..60 min, dry command at
// 60 min, fan only seen at 60:03, dry phase ends at 120 min.
struct Fx {
    DryOutSettings dry;
    SelfClean      sc{dry};

    explicit Fx(Phase upTo = Phase::Idle, bool smart = false)
    {
        dry.smart = smart;
        sc.onState(before(), 0);
        if (upTo == Phase::Idle) return;
        CHECK(isColdCmd(sc.start(0)));
        if (upTo == Phase::StartingCold) return;
        CHECK(!sc.onState(cold(), 3000));
        CHECK(sc.phase() == Phase::Cold);
        if (upTo == Phase::Cold) return;
        CHECK(isDryCmd(sc.onTick(COLD)));
        if (upTo == Phase::StartingDry) return;
        CHECK(!sc.onState(fan(1200), COLD + 3000));
        CHECK(sc.phase() == Phase::Drying);
        if (upTo == Phase::Drying) return;
        CHECK(isFinish(sc.onTick(COLD + 60 * MIN)));
        CHECK(sc.phase() == Phase::Finishing);
    }
};

static void testHappyPath()
{
    Fx f;
    CHECK(f.sc.status() == SelfCleanStatus::Idle && !f.sc.active() && f.sc.canStart());
    CHECK(isColdCmd(f.sc.start(0)));
    CHECK(f.sc.phase() == Phase::StartingCold && f.sc.status() == SelfCleanStatus::Cooling);
    CHECK(!f.sc.start(1000)); // already running
    CHECK(!f.sc.onState(before(), 1000)); // not taken yet
    CHECK(f.sc.phase() == Phase::StartingCold);
    CHECK(!f.sc.onState(cold(), 3000));
    CHECK(f.sc.phase() == Phase::Cold && f.sc.status() == SelfCleanStatus::Cooling);
    CHECK(!f.sc.onTick(30 * MIN));
    CHECK(!f.sc.onTick(COLD - 1));
    CHECK(isDryCmd(f.sc.onTick(COLD)));
    CHECK(f.sc.phase() == Phase::StartingDry && f.sc.status() == SelfCleanStatus::Drying);
    // Straight from cool to fan only: the next poll may still show cool.
    CHECK(!f.sc.onState(cold(), COLD + 1500));
    CHECK(f.sc.phase() == Phase::StartingDry);
    CHECK(!f.sc.onState(fan(), COLD + 3000));
    CHECK(f.sc.phase() == Phase::Drying);
    CHECK(!f.sc.onTick(COLD + 60 * MIN - 1));
    CHECK(isFinish(f.sc.onTick(COLD + 60 * MIN))); // dry-out time, counted from the command
    CHECK(f.sc.phase() == Phase::Finishing && f.sc.status() == SelfCleanStatus::Drying);
    CHECK(!f.sc.onState(before(), COLD + 60 * MIN + 3000));
    CHECK(!f.sc.active() && f.sc.status() == SelfCleanStatus::Idle);
    CHECK(!f.sc.onTick(200 * MIN));
}

static void testStart()
{
    // Not before the aircon answered, nor while it does not answer.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        CHECK(!sc.canStart() && !sc.start(0) && !sc.active());
        sc.onState(before(), 0);
        sc.onState(offline(), 1000);
        CHECK(!sc.canStart() && !sc.start(2000) && !sc.active());
    }
    // From a cooling unit: the first poll may still show the old settings.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        AcState        on = unit(true, AcMode::Cool, AcFan::Auto, 2400);
        sc.onState(on, 0);
        CHECK(isColdCmd(sc.start(0)));
        CHECK(!sc.onState(on, 1000));
        CHECK(sc.phase() == Phase::StartingCold);
        CHECK(!sc.onState(cold(), 3000));
        CHECK(sc.phase() == Phase::Cold);
        CHECK(isDryCmd(sc.onTick(COLD)));
        sc.onState(fan(), COLD + 3000);
        CHECK(isFinish(sc.onTick(COLD + 60 * MIN), AcMode::Cool, AcFan::Auto, 2400)); // restored, off
    }
    // Already set to exactly the cold settings: accepted at once.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.onState(cold(), 0);
        CHECK(isColdCmd(sc.start(0)));
        CHECK(!sc.onState(cold(), 2000));
        CHECK(sc.phase() == Phase::Cold);
    }
    // The unit adjusts the command (e.g. another fan speed): the first new state is the reference.
    {
        Fx      f(Phase::StartingCold);
        AcState adj = cold();
        adj.fan     = AcFan::Auto;
        CHECK(!f.sc.onState(adj, 3000));
        CHECK(f.sc.phase() == Phase::Cold);
        CHECK(!f.sc.onState(adj, 10 * MIN));
        CHECK(f.sc.phase() == Phase::Cold);
    }
    // The unit never takes the command: cancelled after the timeout (tick or state), nothing sent.
    {
        Fx f(Phase::StartingCold);
        CHECK(!f.sc.onTick(kSelfCleanStartTimeoutMs));
        CHECK(f.sc.active());
        CHECK(!f.sc.onTick(kSelfCleanStartTimeoutMs + 1));
        CHECK(!f.sc.active());
    }
    {
        Fx f(Phase::StartingCold);
        CHECK(!f.sc.onState(before(), kSelfCleanStartTimeoutMs + 1));
        CHECK(!f.sc.active());
    }
    // Takes over a running dry-out: its settings are restored at the end.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.onState(unit(true, AcMode::Fan, kDryOutFan), 0);
        CHECK(isColdCmd(sc.start(0, DryOutSaved{AcMode::Dry, 2600, AcFan::Auto, 40, 20})));
        CHECK(!sc.onState(cold(), 3000));
        CHECK(isFinish(sc.stop(5 * MIN), AcMode::Dry, AcFan::Auto, 2600));
    }
}

static void testColdPhase()
{
    // The compressor stops (room at 18 C): no change, the phase ends on time.
    {
        Fx      f(Phase::Cold);
        AcState idle      = cold();
        idle.compressorOn = false;
        idle.roomTemp     = 1800;
        CHECK(!f.sc.onState(idle, 40 * MIN));
        CHECK(f.sc.phase() == Phase::Cold);
        CHECK(isDryCmd(f.sc.onState(idle, COLD)));
    }
    // Sensors change all the time: no user change.
    {
        Fx      f(Phase::Cold);
        AcState s     = cold();
        s.coilTemp    = 900;
        s.compressorHz = 66;
        CHECK(!f.sc.onState(s, 30 * MIN));
        CHECK(f.sc.phase() == Phase::Cold);
    }
    // Link loss: the end time keeps counting; the dry phase starts once the link is back.
    {
        Fx f(Phase::Cold);
        CHECK(!f.sc.onState(offline(), 30 * MIN));
        CHECK(!f.sc.onTick(COLD));
        CHECK(!f.sc.onTick(COLD + 10 * MIN));
        CHECK(f.sc.phase() == Phase::Cold);
        CHECK(isDryCmd(f.sc.onState(cold(), COLD + 15 * MIN)));
        // The dry phase counts from its own start.
        f.sc.onState(fan(), COLD + 15 * MIN + 3000);
        CHECK(!f.sc.onTick(COLD + 75 * MIN - 1));
        CHECK(isFinish(f.sc.onTick(COLD + 75 * MIN)));
    }
    // Link back before the end: carries on, not extended.
    {
        Fx f(Phase::Cold);
        f.sc.onState(offline(), 20 * MIN);
        CHECK(!f.sc.onState(cold(), 40 * MIN));
        CHECK(isDryCmd(f.sc.onTick(COLD)));
    }
}

static void testDryPhase()
{
    // The dry phase runs although "dry-out after cooling" is off (the fixture leaves it off).
    {
        Fx f(Phase::Drying);
        CHECK(!f.dry.enabled && f.sc.phase() == Phase::Drying);
    }
    // The unit does not switch to fan only: switched off (not left cooling at 18 C).
    {
        Fx f(Phase::StartingDry);
        CHECK(!f.sc.onState(cold(), COLD + kSelfCleanStartTimeoutMs));
        CHECK(isFinish(f.sc.onState(cold(), COLD + kSelfCleanStartTimeoutMs + 1)));
    }
    {
        Fx f(Phase::StartingDry);
        CHECK(!f.sc.onTick(COLD + kSelfCleanStartTimeoutMs));
        CHECK(isFinish(f.sc.onTick(COLD + kSelfCleanStartTimeoutMs + 1)));
    }
    // The dry-out time is read when the dry phase starts.
    {
        Fx f(Phase::Cold);
        f.dry.minutes = 20;
        CHECK(isDryCmd(f.sc.onTick(COLD)));
        f.sc.onState(fan(), COLD + 3000);
        CHECK(!f.sc.onTick(COLD + 20 * MIN - 1));
        CHECK(isFinish(f.sc.onTick(COLD + 20 * MIN)));
    }
    // Smart: settled (coil within 1 C of the current room) -> ends after 10 min, tick only.
    {
        Fx f(Phase::Drying, true);
        CHECK(!f.sc.onState(fan(2350, 2500), COLD + 15 * MIN)); // 1.5 C below
        CHECK(!f.sc.onState(fan(2450, 2550), COLD + 20 * MIN)); // room warmer: 1.0 below
        CHECK(!f.sc.onTick(COLD + 30 * MIN - 1));
        CHECK(isFinish(f.sc.onTick(COLD + 30 * MIN)));
    }
    // Smart: settle restart, and the coil may end up above the room.
    {
        Fx f(Phase::Drying, true);
        f.sc.onState(fan(2450), COLD + 20 * MIN);
        CHECK(!f.sc.onState(fan(2300), COLD + 25 * MIN));
        CHECK(!f.sc.onState(fan(2600), COLD + 27 * MIN)); // 1 C above the room
        CHECK(!f.sc.onTick(COLD + 36 * MIN));
        CHECK(isFinish(f.sc.onTick(COLD + 37 * MIN)));
    }
    // Smart: minimum 15 min of drying (fan only seen at 60:03).
    {
        Fx f(Phase::StartingDry, true);
        CHECK(!f.sc.onState(fan(2490), COLD + 3000)); // already settled
        CHECK(!f.sc.onTick(COLD + 10 * MIN + 3000));
        CHECK(!f.sc.onTick(COLD + 15 * MIN + 2999));
        CHECK(isFinish(f.sc.onTick(COLD + 15 * MIN + 3000)));
    }
    // Smart: maximum, and missing temperatures fall back to the timer.
    {
        Fx f(Phase::Drying, true);
        CHECK(!f.sc.onState(fan(std::nullopt), COLD + 20 * MIN));
        CHECK(!f.sc.onTick(COLD + 59 * MIN));
        CHECK(isFinish(f.sc.onTick(COLD + 60 * MIN)));
    }
    // Link loss in the dry phase: the settle time starts again; time up while down ends it once back.
    {
        Fx f(Phase::Drying, true);
        f.sc.onState(fan(2450), COLD + 20 * MIN);
        f.sc.onState(offline(), COLD + 25 * MIN);
        CHECK(!f.sc.onTick(COLD + 30 * MIN));
        CHECK(!f.sc.onState(fan(2450), COLD + 31 * MIN));
        CHECK(!f.sc.onTick(COLD + 40 * MIN));
        CHECK(isFinish(f.sc.onTick(COLD + 41 * MIN)));
    }
    {
        Fx f(Phase::Drying);
        f.sc.onState(offline(), COLD + 30 * MIN);
        CHECK(!f.sc.onTick(COLD + 70 * MIN));
        CHECK(isFinish(f.sc.onState(fan(), COLD + 80 * MIN)));
    }
    // The unit keeps running after "off": resent every 30 s, given up after 3 tries.
    {
        Fx f(Phase::Finishing);
        const uint64_t t = COLD + 60 * MIN;
        CHECK(!f.sc.onTick(t + kDryOutRetryMs - 1));
        CHECK(isFinish(f.sc.onTick(t + kDryOutRetryMs)));
        CHECK(isFinish(f.sc.onTick(t + 2 * kDryOutRetryMs)));
        CHECK(!f.sc.onTick(t + 3 * kDryOutRetryMs));
        CHECK(!f.sc.active());
    }
}

static void testUserCancel()
{
    const Phase phases[] = {Phase::StartingCold, Phase::Cold, Phase::StartingDry, Phase::Drying};
    for (Phase p : phases) {
        // A command from HA: cancelled, the command goes through unchanged.
        {
            Fx        f(p);
            AcCommand c = f.sc.onUserCommand(cmd(std::nullopt, AcMode::Heat));
            CHECK(!f.sc.active() && c.mode == AcMode::Heat && !c.power && !c.setpoint);
        }
        // Off from HA: cancelled, mode, setpoint and fan speed restored.
        {
            Fx        f(p);
            AcCommand c = f.sc.onUserCommand(cmd(false));
            CHECK(!f.sc.active() && isFinish(c));
        }
        // Off from HA with its own mode: kept.
        {
            Fx        f(p);
            AcCommand c = f.sc.onUserCommand(cmd(false, AcMode::Dry));
            CHECK(c.power == false && c.mode == AcMode::Dry && c.setpoint == 2350);
        }
        // Remote: off -> keep it off and restore.
        {
            Fx      f(p);
            // (While starting the cold phase, an off state that differs from the one before counts.)
            AcState off = p == Phase::StartingCold ? unit(false, AcMode::Heat)
                                                   : unit(false, AcMode::Cool, kSelfCleanFan, kSelfCleanSetpoint);
            CHECK(isFinish(f.sc.onState(off, p == Phase::StartingCold ? 2000 : COLD + 30 * MIN)));
            CHECK(!f.sc.active());
        }
        // Remote: another change -> cancelled, nothing sent, left as set.
        {
            Fx      f(p);
            AcState other = unit(true, AcMode::Heat, AcFan::Speed5, 2600);
            CHECK(!f.sc.onState(other, 30 * MIN + (p >= Phase::StartingDry ? COLD : 0)));
            CHECK(!f.sc.active());
        }
    }
    // Remote off before the unit took the cold command (it was on before): off, restored.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.onState(unit(true, AcMode::Cool, AcFan::Auto, 2400), 0);
        sc.start(0);
        CHECK(isFinish(sc.onState(unit(false, AcMode::Cool, AcFan::Auto, 2400), 2000), AcMode::Cool, AcFan::Auto,
                       2400));
        CHECK(!sc.active());
    }
    // Remote setpoint change in the cold phase cancels it (also swing, powerful, econo).
    {
        Fx      f(Phase::Cold);
        AcState s = cold();
        s.swingV  = true;
        CHECK(!f.sc.onState(s, 20 * MIN) && !f.sc.active());
    }
    // While finishing: a user command cancels, nothing restored on top.
    {
        Fx        f(Phase::Finishing);
        AcCommand c = f.sc.onUserCommand(cmd(false));
        CHECK(!f.sc.active() && c.power == false && !c.mode && !c.setpoint);
    }
    {
        Fx      f(Phase::Finishing);
        AcState s = fan();
        s.fan     = AcFan::Speed4;
        CHECK(!f.sc.onState(s, COLD + 61 * MIN) && !f.sc.active());
    }
    // While resuming after a restart.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{false, AcMode::Cool, 2350, AcFan::Speed3, 0, 0});
        CHECK(isFinish(sc.onUserCommand(cmd(false))) && !sc.active());
    }
    // An empty command changes nothing.
    {
        Fx f(Phase::Cold);
        CHECK(f.sc.onUserCommand(AcCommand{}).empty() && f.sc.active());
    }
}

static void testStop()
{
    for (Phase p : {Phase::StartingCold, Phase::Cold, Phase::StartingDry, Phase::Drying}) {
        Fx f(p);
        CHECK(isFinish(f.sc.stop(COLD + 10 * MIN)));
        CHECK(f.sc.phase() == Phase::Finishing);
        CHECK(!f.sc.onState(before(), COLD + 10 * MIN + 3000));
        CHECK(!f.sc.active());
    }
    {
        Fx f(Phase::Finishing);
        CHECK(!f.sc.stop(COLD + 61 * MIN) && f.sc.phase() == Phase::Finishing);
    }
    {
        Fx f;
        CHECK(!f.sc.stop(0) && !f.sc.active());
    }
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Heat, 2200, AcFan::Auto, 30, 10});
        CHECK(isFinish(sc.stop(0), AcMode::Heat, AcFan::Auto, 2200) && !sc.active());
    }
}

static void testPersistence()
{
    // Saved per phase.
    {
        Fx f;
        CHECK(!f.sc.saved(0));
    }
    const SelfCleanSaved coldSaved{false, AcMode::Cool, 2350, AcFan::Speed3, 0, 0};
    {
        Fx f(Phase::StartingCold);
        CHECK(f.sc.saved(1000) == coldSaved);
    }
    {
        Fx f(Phase::Cold);
        CHECK(f.sc.saved(50 * MIN) == coldSaved);
    }
    {
        Fx f(Phase::StartingDry);
        CHECK(f.sc.saved(COLD) == (SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 60, 0}));
    }
    {
        Fx f(Phase::Drying);
        CHECK(f.sc.saved(COLD + 20 * MIN) == (SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 40, 20}));
        CHECK(f.sc.saved(COLD + 22 * MIN) == (SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 40, 20}));
        CHECK(f.sc.saved(COLD + 25 * MIN)->remainingMin == 35);
    }
    {
        Fx f(Phase::Finishing);
        CHECK(f.sc.saved(COLD + 60 * MIN) == (SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 0, 60}));
    }

    // Restart in the cold phase, unit still cooling at 18 C: never resume the cold phase, dry.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(coldSaved);
        CHECK(sc.phase() == Phase::Resuming && sc.active() && sc.status() == SelfCleanStatus::Drying);
        CHECK(sc.saved(0) == coldSaved);
        CHECK(!sc.onState(offline(), 500)); // still waiting for the link
        CHECK(sc.phase() == Phase::Resuming);
        CHECK(isDryCmd(sc.onState(cold(), 1000)));
        CHECK(!sc.onState(cold(), 2000)); // still cool on the next poll
        CHECK(!sc.onState(fan(), 4000));
        CHECK(sc.phase() == Phase::Drying);
        CHECK(isFinish(sc.onTick(1000 + 60 * MIN))); // full dry-out time
    }
    // Restart in the cold phase, unit off (power cut): stay off, restore.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(coldSaved);
        CHECK(isFinish(sc.onState(unit(false, AcMode::Cool, kSelfCleanFan, kSelfCleanSetpoint), 1000)));
        CHECK(!sc.active());
    }
    // Restart in the cold phase, unit on in other settings or in fan only: dropped, nothing sent.
    for (AcState other : {unit(true, AcMode::Heat), unit(true, AcMode::Cool, AcFan::Auto, 2400), fan()}) {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(coldSaved);
        CHECK(!sc.onState(other, 1000));
        CHECK(!sc.active());
    }
    // Restart in the dry phase, unit still in fan only: remaining time, settle time again.
    {
        DryOutSettings d;
        d.smart = true;
        SelfClean sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Dry, 2600, AcFan::Auto, 25, 20});
        CHECK(!sc.onState(fan(2450), 1000));
        CHECK(sc.phase() == Phase::Drying);
        CHECK(!sc.onTick(1000 + 10 * MIN - 1));
        CHECK(isFinish(sc.onTick(1000 + 10 * MIN), AcMode::Dry, AcFan::Auto, 2600)); // dried 20 + 10
    }
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Dry, 2600, AcFan::Auto, 25, 20});
        CHECK(!sc.onState(fan(), 1000));
        CHECK(!sc.onTick(1000 + 25 * MIN - 1));
        CHECK(isFinish(sc.onTick(1000 + 25 * MIN), AcMode::Dry, AcFan::Auto, 2600));
    }
    // Restart while starting the dry phase (unit still cooling): fan only for the remaining time.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 60, 0});
        CHECK(isDryCmd(sc.onState(cold(), 1000)));
        sc.onState(fan(), 3000);
        CHECK(isFinish(sc.onTick(1000 + 60 * MIN)));
    }
    // Restart in the dry phase, unit off: stay off, restore.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 25, 20});
        CHECK(isFinish(sc.onState(unit(false, AcMode::Fan, kSelfCleanFan, kSelfCleanSetpoint), 1000)));
        CHECK(!sc.active());
    }
    // Restart while finishing: still on -> off at once; already off -> restore.
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 0, 60});
        CHECK(isFinish(sc.onState(fan(), 1000)));
        CHECK(sc.phase() == Phase::Finishing);
        CHECK(!sc.onState(before(), 3000) && !sc.active());
    }
    {
        DryOutSettings d;
        SelfClean      sc(d);
        sc.resume(SelfCleanSaved{true, AcMode::Cool, 2350, AcFan::Speed3, 0, 60});
        CHECK(isFinish(sc.onState(before(), 1000)) && !sc.active());
    }
}

// --- interplay with the dry-out, wired like the Bridge -----------------------------------

struct Board {
    DryOutSettings settings; // unused: the dry-out keeps its own
    DryOut         dryOut;
    SelfClean      sc{dryOut.settings()};

    Board()
    {
        dryOut.setEnabled(true, 0);
        CHECK(dryOut.setMinutes(30));
    }

    // Bridge::onAcState. Returns the commands (self clean first, then dry-out).
    std::pair<std::optional<AcCommand>, std::optional<AcCommand>> state(const AcState &s, uint64_t t)
    {
        const bool cleaning = sc.active();
        auto       a        = sc.onState(s, t);
        dryOut.setInhibited(cleaning || sc.active());
        auto b = dryOut.onState(s, t);
        return {a, b};
    }

    std::optional<AcCommand> startClean(uint64_t t) { return sc.canStart() ? sc.start(t, dryOut.takeOver()) : std::nullopt; }
};

static void testInterplay()
{
    // Remote off during the cold phase (after > 5 min of cooling): off, no dry-out.
    {
        Board b;
        b.state(before(), 0);
        CHECK(isColdCmd(b.startClean(0)));
        b.state(cold(), 3000);
        auto [a, d] = b.state(unit(false, AcMode::Cool, kSelfCleanFan, kSelfCleanSetpoint), 30 * MIN);
        CHECK(isFinish(a) && !d);
        CHECK(!b.dryOut.active() && !b.sc.active());
        auto [a2, d2] = b.state(before(), 30 * MIN + 3000); // restored, still off
        CHECK(!a2 && !d2 && !b.dryOut.active());
    }
    // The program's own end (off) starts no dry-out; the dry phase used the dry-out time.
    {
        Board b;
        b.state(before(), 0);
        b.startClean(0);
        b.state(cold(), 3000);
        CHECK(isDryCmd(b.sc.onTick(COLD)));
        b.state(fan(), COLD + 3000);
        CHECK(!b.sc.onTick(COLD + 30 * MIN - 1));
        CHECK(isFinish(b.sc.onTick(COLD + 30 * MIN)));
        auto [a, d] = b.state(before(), COLD + 30 * MIN + 3000);
        CHECK(!a && !d && !b.sc.active() && !b.dryOut.active());
    }
    // Started during a dry-out: takes it over and restores the settings from before the dry-out.
    {
        Board b;
        b.state(unit(true, AcMode::Cool), 0);
        auto [a, d] = b.state(before(), 10 * MIN);
        CHECK(!a && d && d->mode == AcMode::Fan);
        b.state(unit(true, AcMode::Fan, kDryOutFan), 10 * MIN + 3000);
        CHECK(b.dryOut.active());
        CHECK(isColdCmd(b.startClean(12 * MIN)));
        CHECK(!b.dryOut.active() && b.sc.active());
        b.state(cold(), 12 * MIN + 3000);
        CHECK(isFinish(b.sc.stop(20 * MIN))); // cool, 23.5, speed 3: from before the dry-out
    }
    // User change cancels the program; a later normal switch-off after cooling may dry out again.
    {
        Board b;
        b.state(before(), 0);
        b.startClean(0);
        b.state(cold(), 3000);
        auto [a, d] = b.state(unit(true, AcMode::Cool, AcFan::Auto, 2400), 20 * MIN); // remote: cool 24
        CHECK(!a && !d && !b.sc.active());
        auto [a2, d2] = b.state(unit(false, AcMode::Cool, AcFan::Auto, 2400), 40 * MIN);
        CHECK(!a2 && d2 && d2->mode == AcMode::Fan); // normal dry-out after this cooling
    }
}

int main()
{
    testHappyPath();
    testStart();
    testColdPhase();
    testDryPhase();
    testUserCancel();
    testStop();
    testPersistence();
    testInterplay();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
