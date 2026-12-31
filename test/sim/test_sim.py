#!/usr/bin/env python3
"""End-to-end tests: real firmware S21 code (S21Aircon, S21Link, Codec; built for
the host with shims) talks to tools/s21sim.py over a pseudo-terminal.

Run with test/run_sim_tests.sh (Linux or WSL; needs g++ and pyserial).
"""

import json
import os
import pty
import random
import select
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import s21sim  # noqa: E402
from s21sim import ACK, NAK, STX, ETX, Aircon, Simulator, build_frame, checksum  # noqa: E402

HARNESS = os.environ.get("HARNESS", os.path.join(ROOT, "build", "test", "s21_harness"))


class SimTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.master, cls.slave = pty.openpty()
        cls.logs = []
        cls.sim = Simulator(os.ttyname(cls.slave), drift=False, reply_delay=0.005, log=cls.logs.append)
        cls.sim.start()

    @classmethod
    def tearDownClass(cls):
        cls.sim.stop()
        os.close(cls.master)
        os.close(cls.slave)

    def setUp(self):
        with self.sim.lock:
            self.sim.ac = Aircon()
            self.sim.disabled.clear()
            self.sim.silent = False
        self.logs.clear()
        self._drain()

    # --- helpers

    def _drain(self):
        while select.select([self.master], [], [], 0.05)[0]:
            os.read(self.master, 256)

    def harness(self, *ops, on_sync=()):
        """Run the harness; returns (states, checksums). on_sync: callables, one per 'sync' op."""
        self.published = []
        self.dry_phases = []
        self.sc_phases = []
        with tempfile.TemporaryFile("w+") as err:
            states, sums, syncs = [], [], list(on_sync)
            with subprocess.Popen([HARNESS, str(self.master), *ops], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=err, text=True,
                                  pass_fds=(self.master,)) as proc:
                for line in proc.stdout:
                    line = line.strip()
                    if line == "SYNC":
                        with self.sim.lock:
                            syncs.pop(0)(self.sim)
                        proc.stdin.write("\n")
                        proc.stdin.flush()
                    elif line.startswith("{"):
                        states.append(json.loads(line))
                    elif line.startswith("CHECKSUM "):
                        sums.append(int(line.split()[1], 16))
                    elif line.startswith("PUBLISHED "):
                        self.published.append(int(line.split()[1]))
                    elif line.startswith("DRYOUT "):
                        self.dry_phases.append(line.split()[1])
                    elif line.startswith("SELFCLEAN "):
                        self.sc_phases.append(tuple(line.split()[1:3]))
                rc = proc.wait(timeout=60)
            err.seek(0)
            log = err.read()
        self.assertEqual(rc, 0, "harness failed:\n" + log)
        self.assertEqual(syncs, [], "not all sync callbacks used")
        self.last_firmware_log = log
        return states, sums

    def state(self, *setup_ops):
        states, _ = self.harness(*setup_ops, "print")
        return states[-1]

    def set_ac(self, **kw):
        with self.sim.lock:
            for k, v in kw.items():
                setattr(self.sim.ac, k, v)

    def raw(self, frame, expect):
        """Write raw bytes to the simulator and read `expect` bytes back."""
        self._drain()
        os.write(self.master, frame)
        got = b""
        deadline = time.monotonic() + 1.0
        while len(got) < expect and time.monotonic() < deadline:
            if select.select([self.master], [], [], 0.05)[0]:
                got += os.read(self.master, 64)
        return got

    # --- encodings against the documentation examples

    def test_encoders_match_documented_examples(self):
        self.assertEqual(s21sim.encode_temp(26.5), b"562+")   # SH562+
        self.assertEqual(s21sim.encode_temp(2.5), b"520+")    # Sa520+
        self.assertEqual(s21sim.encode_temp(27.5), b"572+")   # SI572+
        self.assertEqual(s21sim.encode_temp(32.1), b"123+")
        self.assertEqual(s21sim.encode_temp(-5.5), b"550-")
        self.assertEqual(s21sim.encode_temp(0.0), b"000+")
        self.assertEqual(s21sim.encode_hz(54), b"450")        # Sd450
        self.assertEqual(s21sim.encode_hz(65), b"560")
        self.assertEqual(s21sim.encode_g9_temp(22.0), 0xAC)   # G9 example ac:aa
        self.assertEqual(s21sim.encode_g9_temp(21.0), 0xAA)
        self.assertEqual(s21sim.encode_setpoint(18.0), ord("@"))
        self.assertEqual(s21sim.encode_setpoint(18.5), ord("A"))
        self.assertEqual(s21sim.encode_setpoint(29.5), ord("W"))
        self.assertEqual(s21sim.encode_setpoint(30.0), ord("X"))
        for half in range(36, 61):
            c = half / 2
            self.assertEqual(s21sim.decode_setpoint(s21sim.encode_setpoint(c)), c)

    def test_checksum_matches_firmware(self):
        rng = random.Random(21)
        bodies = [bytes(rng.randrange(0x20, 0x100) for _ in range(rng.randrange(2, 8))) for _ in range(300)]
        # bodies whose plain sum hits each escaped value
        for target in (STX, ETX, ACK, NAK):
            x = (target - ord("F") - ord("1")) & 0xFF
            bodies.append(b"F1" + bytes([x]))
            self.assertEqual(checksum(b"F1" + bytes([x])), target + 2)
        _, sums = self.harness(*("checksum:" + b.hex() for b in bodies))
        self.assertEqual(sums, [checksum(b) for b in bodies])

    # --- raw framing (simulator alone)

    def test_raw_query_gets_ack_and_valid_reply(self):
        self.set_ac(power=True, mode="cool", setpoint=23.5, fan="3")
        got = self.raw(build_frame(b"F1", b""), 1 + 8)
        self.assertEqual(got[0], ACK)
        frame = got[1:]
        self.assertEqual(frame[0], STX)
        self.assertEqual(frame[-1], ETX)
        self.assertEqual(frame[1:3], b"G1")
        self.assertEqual(frame[3:7], b"13" + bytes([s21sim.encode_setpoint(23.5)]) + b"5")
        self.assertEqual(frame[7], checksum(frame[1:7]))
        os.write(self.master, bytes([ACK]))

    def test_raw_rejections(self):
        bad = bytearray(build_frame(b"F1", b""))
        bad[3] ^= 0x01
        self.assertEqual(self.raw(bytes(bad), 1), bytes([NAK]))
        self.assertEqual(self.raw(build_frame(b"F2", b""), 1), bytes([NAK]))           # unknown query
        self.assertEqual(self.raw(build_frame(b"D1", b"13@"), 1), bytes([NAK]))        # 3 bytes
        self.assertEqual(self.raw(build_frame(b"D1", b"13\x80A"), 1), bytes([NAK]))    # setpoint N/A
        self.assertEqual(self.raw(build_frame(b"D1", b"1X@A"), 1), bytes([NAK]))       # bad mode
        self.assertEqual(self.raw(build_frame(b"D5", b"3?00"), 1), bytes([NAK]))       # bad swing
        self.assertEqual(self.raw(build_frame(b"D1", b"14HB"), 1), bytes([ACK]))
        with self.sim.lock:
            self.assertEqual((self.sim.ac.power, self.sim.ac.mode, self.sim.ac.setpoint, self.sim.ac.fan),
                             (True, "heat", 22.0, "quiet"))

    # --- firmware reads the simulator

    def test_poll_decodes_everything(self):
        self.set_ac(power=True, mode="cool", setpoint=23.5, fan="3", swing_v=True,
                    room=24.3, outdoor=-5.5, coil=12.0, compressor_hz=54)
        s = self.state("poll")
        self.assertEqual(s, {"online": True, "power": True, "mode": "cool", "setpoint": 2350, "fan": "3",
                             "swingV": True, "swingH": False, "powerful": False, "econo": False,
                             "room": 2430, "outdoor": -550, "coil": 1200, "compressorOn": True, "hz": 54,
                             "supportedRH": True, "supportedRa": True})

    def test_modes(self):
        for mode, action, expect in (("cool", b"0", "cool"), ("heat", b"0", "heat"), ("fan", b"0", "fan"),
                                     ("auto", b"0", "auto"), ("auto", b"7", "auto")):
            self.set_ac(mode=mode, auto_action=action, setpoint=25.0)
            s = self.state("poll")
            self.assertEqual((s["mode"], s["setpoint"]), (expect, 2500), mode)

    def test_dry_mode_keeps_last_setpoint(self):
        # Dry reports setpoint 0x80 (N/A): the firmware must keep what it had.
        self.set_ac(mode="cool", setpoint=24.0)
        states, _ = self.harness("poll", "print", "sync", "poll", "print",
                                 on_sync=[lambda sim: sim.ac.__setattr__("mode", "dry") or
                                          sim.ac.__setattr__("setpoint", 27.0)])
        self.assertEqual((states[0]["mode"], states[0]["setpoint"]), ("cool", 2400))
        self.assertEqual((states[1]["mode"], states[1]["setpoint"]), ("dry", 2400))

    def test_fans(self):
        for fan in s21sim.FANS:
            self.set_ac(fan=fan)
            self.assertEqual(self.state("poll")["fan"], fan)

    def test_quiet_transitions_within_one_session(self):
        def set_fan(f):
            return lambda sim: setattr(sim.ac, "fan", f)
        self.set_ac(fan="quiet")
        states, _ = self.harness("poll", "print", "sync", "poll", "print", "sync", "poll", "print",
                                 "sync", "poll", "print",
                                 on_sync=[set_fan("auto"), set_fan("quiet"), set_fan("2")])
        self.assertEqual([s["fan"] for s in states], ["quiet", "auto", "quiet", "2"])

    def test_remote_changes_are_picked_up(self):
        def change(sim):
            sim.ac.power, sim.ac.mode, sim.ac.setpoint = True, "heat", 26.5
            sim.ac.swing_h = True
            sim.ac.powerful = True
            sim.ac.econo = True
            sim.ac.room = 19.8
        states, _ = self.harness("poll", "print", "sync", "poll", "print", on_sync=[change])
        a, b = states
        self.assertEqual((a["power"], a["mode"], a["powerful"], a["econo"]), (False, "cool", False, False))
        self.assertEqual((b["power"], b["mode"], b["setpoint"], b["swingH"], b["powerful"], b["econo"], b["room"]),
                         (True, "heat", 2650, True, True, True, 1980))

    def test_compressor(self):
        self.set_ac(compressor_hz=0)
        s = self.state("poll")
        self.assertEqual((s["compressorOn"], s["hz"]), (False, 0))
        self.set_ac(compressor_hz=999)  # "no value" on some units
        s = self.state("poll")
        self.assertEqual((s["compressorOn"], s["hz"]), (False, 0))

    def test_f9_fallback_without_rh_ra(self):
        self.set_ac(room=24.3, outdoor=-5.5)
        with self.sim.lock:
            self.sim.disabled.update({"RH", "Ra"})
        s = self.state("poll:4")
        self.assertFalse(s["supportedRH"])
        self.assertFalse(s["supportedRa"])
        self.assertEqual((s["room"], s["outdoor"]), (2450, -550))  # G9 has 0.5 C resolution
        self.assertIn("RH not supported", self.last_firmware_log)

    def test_offline_and_back(self):
        def silent(on):
            return lambda sim: setattr(sim, "silent", on)
        states, _ = self.harness("poll", "print", "sync", "poll:3", "print", "sync", "poll", "print",
                                 on_sync=[silent(True), silent(False)])
        self.assertEqual([s["online"] for s in states], [True, False, True])

    # --- firmware writes to the simulator

    def test_send_d1(self):
        s = self.state("poll", "send:power=1,mode=heat,setpoint=2150,fan=quiet", "poll")
        with self.sim.lock:
            ac = self.sim.ac
            self.assertEqual((ac.power, ac.mode, ac.setpoint, ac.fan), (True, "heat", 21.5, "quiet"))
        self.assertEqual((s["power"], s["mode"], s["setpoint"], s["fan"]), (True, "heat", 2150, "quiet"))
        s = self.state("poll", "send:power=0", "poll")
        with self.sim.lock:
            self.assertEqual((self.sim.ac.power, self.sim.ac.mode, self.sim.ac.setpoint, self.sim.ac.fan),
                             (False, "heat", 21.5, "quiet"))
        self.assertFalse(s["power"])

    def test_send_every_mode_and_fan(self):
        for mode in ("auto", "dry", "cool", "heat", "fan"):
            self.state("poll", f"send:power=1,mode={mode}", "poll")
            with self.sim.lock:
                self.assertEqual(self.sim.ac.mode, mode)
        for fan in s21sim.FANS:
            s = self.state("poll", f"send:fan={fan}", "poll")
            with self.sim.lock:
                self.assertEqual(self.sim.ac.fan, fan)
            self.assertEqual(s["fan"], fan)

    def test_all_setpoints(self):
        targets = list(range(1800, 3001, 50))
        ops = ["poll"]
        for t in targets:
            ops += [f"send:setpoint={t}", "poll", "print"]
        states, _ = self.harness(*ops)
        self.assertEqual([s["setpoint"] for s in states], targets)

    def test_setpoint_clamping_and_rounding(self):
        for sent, expect in ((3200, 30.0), (1600, 18.0), (2234, 22.5), (2224, 22.0)):
            s = self.state("poll", f"send:setpoint={sent}", "poll")
            with self.sim.lock:
                self.assertEqual(self.sim.ac.setpoint, expect, sent)
            self.assertEqual(s["setpoint"], int(expect * 100))

    def test_publish_after_command_even_if_unchanged(self):
        """HA has already stored what it wrote. When the unit does not change (value
        rounded to what it had, or refused), the backend must still publish once so the
        Zigbee attributes get the real value back; and not right away (a unit that applies
        late would flash the old value), but on the second poll."""
        with self.sim.lock:
            self.sim.ac.setpoint = 22.5
        self.harness("poll", "listen", "poll")
        self.assertEqual(self.published, [], "no change, no command: nothing published")

        self.harness("poll", "listen", "send:setpoint=2234", "poll")  # rounds to 22.5 = unchanged
        self.assertEqual(self.published, [], "first poll after the command: not yet")
        self.harness("poll", "listen", "send:setpoint=2234", "poll", "poll", "poll")
        self.assertEqual(self.published, [2250], "second poll: published once, then quiet again")

        self.harness("poll", "listen", "send:setpoint=2400", "poll")
        self.assertEqual(self.published, [2400], "a real change is published at once")

    # --- dry-out after cooling (bridge/DryOut on top of the real S21 code)

    MIN = 60 * 1000

    def _ac(self):
        with self.sim.lock:
            ac = self.sim.ac
            return ac.power, ac.mode, ac.setpoint, ac.fan

    def _cooled_then_remote_off(self, minutes=15):
        """Ops: unit cools 6 min, then the remote switches it off. Leaves the dry-out running."""
        self.set_ac(power=True, mode="cool", setpoint=23.5, fan="3")
        ops = [f"dryout:{minutes}", "clock:0", "poll", "dryphase",
               f"clock:{6 * self.MIN}", "sync",       # remote: off
               "poll", "dryphase",                     # off seen -> fan only sent
               "poll", "dryphase", "print"]            # unit reads back fan only
        return ops, [lambda sim: setattr(sim.ac, "power", False)]

    def test_dry_out_after_cooling(self):
        ops, syncs = self._cooled_then_remote_off(15)
        end = 6 * self.MIN + 15 * self.MIN
        states, _ = self.harness(*ops, f"clock:{end - 1}", "poll", "dryphase",
                                 f"clock:{end}", "dryphase", "poll", "dryphase", "print", on_sync=syncs)
        self.assertEqual(self.dry_phases, ["idle", "starting", "running", "running", "finishing", "idle"])
        running, after = states
        self.assertEqual((running["power"], running["mode"], running["fan"]), (True, "fan", "1"))
        # Off, with mode, setpoint and fan speed from before the dry-out.
        self.assertEqual((after["power"], after["mode"], after["setpoint"], after["fan"]), (False, "cool", 2350, "3"))
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))

    def test_dry_out_not_after_short_run_heat_or_disabled(self):
        for mode, minutes_on in (("cool", 4), ("heat", 30), ("fan", 30)):
            with self.subTest(mode=mode, minutes_on=minutes_on):
                self.set_ac(power=True, mode=mode, setpoint=23.5, fan="3")
                self.harness("dryout:15", "clock:0", "poll", f"clock:{minutes_on * self.MIN}", "sync", "poll",
                             "poll", "dryphase", on_sync=[lambda sim: setattr(sim.ac, "power", False)])
                self.assertEqual(self.dry_phases, ["idle"])
                self.assertEqual(self._ac()[0], False)
        # Feature off: the harness without dryout: never sends anything after "off".
        self.set_ac(power=True, mode="cool", setpoint=23.5, fan="3")
        self.harness("clock:0", "poll", f"clock:{30 * self.MIN}", "sync", "poll", "poll", "dryphase",
                     on_sync=[lambda sim: setattr(sim.ac, "power", False)])
        self.assertEqual(self.dry_phases, ["idle"])
        self.assertEqual(self._ac()[0], False)

    def test_dry_out_remote_change_cancels(self):
        ops, syncs = self._cooled_then_remote_off(15)
        def remote_cool(sim):
            sim.ac.mode = "cool"
            sim.ac.fan = "auto"
        self.harness(*ops, "sync", "poll", "dryphase", f"clock:{60 * self.MIN}", "poll", "dryphase",
                     on_sync=syncs + [remote_cool])
        self.assertEqual(self.dry_phases[-2:], ["idle", "idle"])
        self.assertEqual(self._ac(), (True, "cool", 23.5, "auto"))  # left as the user set it

    def test_dry_out_remote_off_keeps_it_off_and_restores(self):
        ops, syncs = self._cooled_then_remote_off(15)
        states, _ = self.harness(*ops, "sync", "poll", "dryphase", "poll", "poll", "dryphase", "print",
                                 f"clock:{60 * self.MIN}", "poll", "dryphase",
                                 on_sync=syncs + [lambda sim: setattr(sim.ac, "power", False)])
        self.assertEqual(self.dry_phases[-3:], ["idle", "idle", "idle"])
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))      # off, settings restored
        self.assertEqual((states[-1]["power"], states[-1]["mode"]), (False, "cool"))

    def test_dry_out_user_off_from_ha_restores(self):
        ops, syncs = self._cooled_then_remote_off(15)
        self.harness(*ops, "user:power=off", "poll", "poll", "dryphase", f"clock:{60 * self.MIN}", "poll",
                     "dryphase", on_sync=syncs)
        self.assertEqual(self.dry_phases[-2:], ["idle", "idle"])
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))

    def test_dry_out_finishes_after_link_loss(self):
        ops, syncs = self._cooled_then_remote_off(15)
        end = 6 * self.MIN + 15 * self.MIN
        def silent(on):
            return lambda sim: setattr(sim, "silent", on)
        states, _ = self.harness(*ops, "sync", "poll:3", "print", f"clock:{end + 5 * self.MIN}", "dryphase",
                                 "sync", "poll", "dryphase", "poll", "dryphase", "print",
                                 on_sync=syncs + [silent(True), silent(False)])
        offline, after = states[-2], states[-1]
        self.assertFalse(offline["online"])
        # Time ran out while the unit did not answer: still running, finished once it is back.
        self.assertEqual(self.dry_phases[-3:], ["running", "finishing", "idle"])
        self.assertEqual((after["online"], after["power"], after["mode"]), (True, False, "cool"))
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))

    # --- self clean program (bridge/SelfClean, wired like the Bridge)

    def _cold_running(self, minutes=20, extra=()):
        """Ops: unit off (cool 23.5, speed 3), self clean started at t=0, cold phase running."""
        self.set_ac(power=False, mode="cool", setpoint=23.5, fan="3", room=25.0, coil=25.0)
        return [f"drymin:{minutes}", *extra, "clock:0", "poll", "selfclean:start", "scphase",
                "poll", "scphase", "print"]

    def test_self_clean_full_cycle(self):
        cold_end = 60 * self.MIN
        ops = self._cold_running(20)
        states, _ = self.harness(
            *ops,
            f"clock:{cold_end - 1}", "poll", "scphase",
            f"clock:{cold_end}", "scphase", "poll", "scphase", "print",   # fan only, low
            f"clock:{cold_end + 20 * self.MIN - 1}", "poll", "scphase",
            f"clock:{cold_end + 20 * self.MIN}", "scphase", "poll", "scphase", "print", "dryphase")
        self.assertEqual(self.sc_phases, [
            ("starting_cold", "cooling"), ("cold", "cooling"), ("cold", "cooling"),
            ("starting_dry", "drying"), ("drying", "drying"), ("drying", "drying"),
            ("finishing", "drying"), ("idle", "idle")])
        cold, dry, after = states
        self.assertEqual((cold["power"], cold["mode"], cold["setpoint"], cold["fan"]), (True, "cool", 1800, "1"))
        self.assertEqual((dry["power"], dry["mode"], dry["fan"]), (True, "fan", "1"))
        # Off, with mode, setpoint and fan speed from before; the dry-out (off) never ran.
        self.assertEqual((after["power"], after["mode"], after["setpoint"], after["fan"]), (False, "cool", 2350, "3"))
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))
        self.assertEqual(self.dry_phases, ["idle"])

    def test_self_clean_smart_dry_phase(self):
        cold_end = 60 * self.MIN
        ops = self._cold_running(60, extra=("smart:on",))
        def coil(c, room):
            return lambda sim: (setattr(sim.ac, "coil", c), setattr(sim.ac, "room", room))
        self.harness(
            *ops, "sync", "poll",                                   # coil 9 C in the cold phase
            f"clock:{cold_end}", "poll", "scphase",                 # drying
            f"clock:{cold_end + 5 * self.MIN}", "sync", "poll",     # coil 25.5 / room 26: within 1 C
            f"clock:{cold_end + 15 * self.MIN - 1}", "scphase",     # settled 10 min, dried < 15 min
            f"clock:{cold_end + 15 * self.MIN}", "scphase", "poll", "scphase",
            on_sync=[coil(9.0, 21.0), coil(25.5, 26.0)])
        self.assertEqual([p for p, _ in self.sc_phases[-4:]], ["drying", "drying", "finishing", "idle"])
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))

    def test_self_clean_remote_off_no_dry_out(self):
        # Dry-out after cooling is on, and the unit cooled > 5 min: still no dry-out after "off".
        ops = self._cold_running(20, extra=("dryout:20",))
        self.harness(*ops, f"clock:{20 * self.MIN}", "sync", "poll", "scphase", "dryphase",
                     "poll", "poll", "scphase", "dryphase",
                     on_sync=[lambda sim: setattr(sim.ac, "power", False)])
        self.assertEqual(self.sc_phases[-2:], [("idle", "idle"), ("idle", "idle")])
        self.assertEqual(self.dry_phases, ["idle", "idle"])
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))  # off, settings restored

    def test_self_clean_remote_change_cancels(self):
        ops = self._cold_running(20)
        def remote(sim):
            sim.ac.setpoint = 24.0
            sim.ac.fan = "auto"
        self.harness(*ops, f"clock:{20 * self.MIN}", "sync", "poll", "scphase",
                     f"clock:{70 * self.MIN}", "poll", "scphase", on_sync=[remote])
        self.assertEqual(self.sc_phases[-2:], [("idle", "idle"), ("idle", "idle")])
        self.assertEqual(self._ac(), (True, "cool", 24.0, "auto"))  # left as the user set it

    def test_self_clean_stop_and_user_off(self):
        ops = self._cold_running(20)
        self.harness(*ops, "selfclean:stop", "scphase", "poll", "poll", "scphase")
        self.assertEqual(self.sc_phases[-2:], [("finishing", "drying"), ("idle", "idle")])
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))
        ops = self._cold_running(20)
        self.harness(*ops, "user:power=off", "scphase", "poll", "poll")
        self.assertEqual(self.sc_phases[-1], ("idle", "idle"))
        self.assertEqual(self._ac(), (False, "cool", 23.5, "3"))

    def test_self_clean_cold_phase_not_extended_by_link_loss(self):
        ops = self._cold_running(20)
        def silent(on):
            return lambda sim: setattr(sim, "silent", on)
        self.harness(*ops, f"clock:{20 * self.MIN}", "sync", "poll:3",
                     f"clock:{70 * self.MIN}", "scphase",            # end passed while offline
                     "sync", "poll", "scphase", "poll", "scphase", "print",
                     on_sync=[silent(True), silent(False)])
        self.assertEqual(self.sc_phases[-3:], [("cold", "cooling"), ("starting_dry", "drying"),
                                               ("drying", "drying")])
        self.assertEqual(self._ac()[:2], (True, "fan"))

    def test_swing(self):
        for v in (False, True):
            for h in (False, True):
                s = self.state("poll", f"send:swingV={int(v)},swingH={int(h)}", "poll")
                with self.sim.lock:
                    self.assertEqual((self.sim.ac.swing_v, self.sim.ac.swing_h), (v, h))
                self.assertEqual((s["swingV"], s["swingH"]), (v, h))

    def test_powerful_and_econo_keep_other_bits(self):
        with self.sim.lock:
            self.sim.ac.g6 = bytearray(b"@0<0")   # comfort bit (0x40) and sensor bits set
            self.sim.ac.g7 = bytearray(b"5000")   # demand 95 %
        s = self.state("poll", "send:powerful=1,econo=1", "poll")
        with self.sim.lock:
            self.assertEqual(bytes(self.sim.ac.g6), b"B0<0")
            self.assertEqual(bytes(self.sim.ac.g7[:2]), b"52")
        self.assertEqual((s["powerful"], s["econo"]), (True, True))
        s = self.state("poll", "send:powerful=0,econo=0", "poll")
        with self.sim.lock:
            self.assertEqual(bytes(self.sim.ac.g6), b"@0<0")
            self.assertEqual(bytes(self.sim.ac.g7[:2]), b"50")
        self.assertEqual((s["powerful"], s["econo"]), (False, False))

    def test_powerful_not_sent_without_f6(self):
        with self.sim.lock:
            self.sim.disabled.add("F6")
        self.state("poll", "send:powerful=1", "poll")
        with self.sim.lock:
            self.assertFalse(self.sim.ac.powerful)
        self.assertIn("powerful: unit did not report F6 yet", self.last_firmware_log)

    # --- room model

    def test_room_model(self):
        ac = Aircon(power=True, mode="cool", setpoint=22.0, room=26.0, outdoor=31.0)
        sim = type("S", (), {"ac": ac})()
        Simulator.step(sim, 1.0)
        self.assertLess(ac.room, 26.0)
        self.assertGreater(ac.compressor_hz, 0)
        lowest = ac.room
        for _ in range(300):
            Simulator.step(sim, 1.0)
            lowest = min(lowest, ac.room)
        self.assertGreaterEqual(lowest, 22.0)               # never cools below the setpoint
        self.assertLess(ac.room, 22.1)                      # and holds it (thermostat cycling)
        ac.mode, ac.setpoint = "auto", 25.0                 # auto below setpoint -> heating ('7')
        Simulator.step(sim, 1.0)
        self.assertEqual(ac.auto_action, b"7")
        self.assertGreater(ac.room, 22.0)
        ac.power = False
        Simulator.step(sim, 1.0)
        self.assertEqual(ac.compressor_hz, 0)

    # --- console

    def test_console_commands(self):
        run = lambda line: s21sim.run_command(self.sim, line)  # noqa: E731
        for line in ("power on", "mode heat", "set 21.5", "fan quiet", "swing both", "powerful on",
                     "econo on", "room 19.5", "outdoor -3", "coil 40", "hz 60", "disable RH Ra", "enable Ra"):
            self.assertTrue(run(line))
        with self.sim.lock:
            ac = self.sim.ac
            self.assertEqual((ac.power, ac.mode, ac.setpoint, ac.fan, ac.swing_v, ac.swing_h, ac.powerful,
                              ac.econo, ac.room, ac.outdoor, ac.coil, ac.compressor_hz),
                             (True, "heat", 21.5, "quiet", True, True, True, True, 19.5, -3.0, 40.0, 60))
            self.assertEqual(self.sim.disabled, {"RH"})
        run("set 21.3")            # rejected: not a 0.5 step
        run("set 31")              # rejected: out of range
        run("fan 6")               # rejected
        with self.sim.lock:
            self.assertEqual((self.sim.ac.setpoint, self.sim.ac.fan), (21.5, "quiet"))
        self.assertFalse(run("quit"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
