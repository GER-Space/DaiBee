#!/usr/bin/env python3
"""DaiBee S21 simulator: pretends to be a Daikin indoor unit on the S21 port.

Connect a USB-TTL adapter (e.g. CH340) through the level shifter to the
ESP32-H2 (adapter TXD -> GPIO10, GPIO11 -> adapter RXD, common GND) and run:

    python tools/s21sim.py COM6            (Windows)
    python3 tools/s21sim.py /dev/ttyUSB0   (Linux / WSL)

Needs pyserial:  pip install pyserial

The simulator answers the queries DaiBee polls (F1 F5 F6 F7 F9 RH Ra RI Rd RG)
and applies the writes it sends (D1 D5 D6 D7). Everything else gets a NAK,
like a unit that does not know the command. Type "help" at the prompt to
change the simulated unit (as if someone used the IR remote) or to simulate
faults (unsupported queries, unit not answering).

Reply formats follow the Faikout S21 protocol wiki
(codeberg.org/RevK/ESP32-Faikout/wiki/S21-Protocol). It is an independent
implementation for testing DaiBee, not a copy of any Daikin firmware.
"""

from __future__ import annotations

import argparse
import sys
import threading
import time
from dataclasses import dataclass, field

try:
    import serial
    import serial.tools.list_ports
except ImportError:  # pragma: no cover
    sys.exit("pyserial is missing. Install it with:  pip install pyserial")

# --- framing -------------------------------------------------------------------

STX = 0x02
ETX = 0x03
ACK = 0x06
NAK = 0x15

FRAME_TIMEOUT_S = 0.5   # a started frame must be complete within this time
MAX_FRAME_BODY = 40      # cmd + payload + checksum; longer means line noise


def checksum(body: bytes) -> int:
    """Sum of command and payload bytes; control byte values are sent +2."""
    s = sum(body) & 0xFF
    if s in (STX, ETX, ACK, NAK):
        s = (s + 2) & 0xFF
    return s


def build_frame(cmd: bytes, payload: bytes) -> bytes:
    body = cmd + payload
    return bytes([STX]) + body + bytes([checksum(body), ETX])


# --- value encodings ---------------------------------------------------------------

SETPOINT_MIN = 18.0   # '@'
SETPOINT_MAX = 30.0   # 'X'

MODE_TO_CHAR = {"dry": b"2", "cool": b"3", "heat": b"4", "fan": b"6"}  # auto: see Aircon.g1_mode
CHAR_TO_MODE = {ord("0"): "auto", ord("1"): "auto", ord("7"): "auto",
                ord("2"): "dry", ord("3"): "cool", ord("4"): "heat", ord("6"): "fan"}

FANS = ("auto", "quiet", "1", "2", "3", "4", "5")
FAN_TO_CHAR = {"auto": b"A", "quiet": b"B", "1": b"3", "2": b"4", "3": b"5", "4": b"6", "5": b"7"}
CHAR_TO_FAN = {v[0]: k for k, v in FAN_TO_CHAR.items()}

SWING_TO_CHAR = {(False, False): b"0", (True, False): b"1", (False, True): b"2", (True, True): b"7"}
CHAR_TO_SWING = {v[0]: k for k, v in SWING_TO_CHAR.items()}


def encode_setpoint(celsius: float) -> int:
    """'@' (0x40) = 18.0 C, +1 per 0.5 C."""
    return 28 + int(round(celsius * 2))


def decode_setpoint(b: int) -> float | None:
    if not 0x30 <= b < 0x80:
        return None
    return (b - 28) / 2


def encode_temp(celsius: float) -> bytes:
    """RH/Ra/RI reply: tenths of a degree, digits reversed, sign last. 26.5 -> b'562+'."""
    tenths = int(round(celsius * 10))
    tenths = max(-999, min(999, tenths))
    digits = "%03d" % abs(tenths)
    return (digits[::-1] + ("-" if tenths < 0 else "+")).encode("ascii")


def encode_hz(hz: int) -> bytes:
    """Rd reply: Hz, digits reversed, no sign. 54 -> b'450'."""
    hz = max(0, min(999, int(hz)))
    return ("%03d" % hz)[::-1].encode("ascii")


def encode_g9_temp(celsius: float) -> int:
    """G9 temperature byte: 0x80 + 2 * C (0.5 C resolution)."""
    return max(0x01, min(0xFE, 0x80 + int(round(celsius * 2))))


# --- simulated unit ----------------------------------------------------------------

@dataclass
class Aircon:
    power: bool = False
    mode: str = "cool"                 # auto, dry, cool, heat, fan
    setpoint: float = 22.0
    fan: str = "auto"                  # see FANS
    swing_v: bool = False
    swing_h: bool = False
    # G6/G7 are kept as raw bytes so writes keep bits the simulator does not model.
    g6: bytearray = field(default_factory=lambda: bytearray(b"0000"))
    g7: bytearray = field(default_factory=lambda: bytearray(b"0000"))
    room: float = 26.0
    outdoor: float = 31.0
    coil: float = 26.0
    compressor_hz: int = 0
    auto_action: bytes = b"0"          # what G1 reports in auto: '0' cooling, '7' heating (last one when idle)

    @property
    def powerful(self) -> bool:
        return bool(self.g6[0] & 0x02)

    @powerful.setter
    def powerful(self, on: bool) -> None:
        self.g6[0] = (self.g6[0] & ~0x02 & 0xFF) | (0x02 if on else 0x00)

    @property
    def econo(self) -> bool:
        return self.g7[1] == ord("2")

    @econo.setter
    def econo(self, on: bool) -> None:
        self.g7[1] = ord("2") if on else ord("0")

    def g1_mode(self) -> bytes:
        return self.auto_action if self.mode == "auto" else MODE_TO_CHAR[self.mode]

    def describe(self) -> str:
        swing = {(False, False): "off", (True, False): "vertical",
                 (False, True): "horizontal", (True, True): "both"}[(self.swing_v, self.swing_h)]
        fan = self.fan if self.fan in ("auto", "quiet") else "speed " + self.fan
        return (f"power {'on' if self.power else 'off'}, {self.mode}, setpoint {self.setpoint:.1f} C, "
                f"fan {fan}, swing {swing}, powerful {'on' if self.powerful else 'off'}, "
                f"econo {'on' if self.econo else 'off'}\n"
                f"  room {self.room:.1f} C, outdoor {self.outdoor:.1f} C, coil {self.coil:.1f} C, "
                f"compressor {self.compressor_hz} Hz")


QUERIES = ("F1", "F5", "F6", "F7", "F9", "RH", "Ra", "RI", "Rd", "RG")
WRITES = ("D1", "D5", "D6", "D7")


class Simulator:
    def __init__(self, port: str, verbose: bool = False, drift: bool = True,
                 reply_delay: float = 0.02, log=print):
        self.ac = Aircon()
        self.lock = threading.RLock()
        self.disabled: set[str] = set()     # commands answered with NAK
        self.silent = False                 # unit does not answer at all
        self.drift = drift
        self.verbose = verbose
        self.reply_delay = reply_delay
        self.log = log
        self.stats = {"frames": 0, "nak": 0, "bad_checksum": 0, "noise": 0}
        self._last_frame = float("-inf")
        self._stop = threading.Event()
        self._threads: list[threading.Thread] = []
        self.ser = serial.Serial(port, baudrate=2400, bytesize=serial.EIGHTBITS,
                                 parity=serial.PARITY_EVEN, stopbits=serial.STOPBITS_TWO,
                                 timeout=0.05, xonxoff=False, rtscts=False, dsrdtr=False)

    # --- lifecycle

    def start(self) -> None:
        for target, name in ((self._serial_loop, "s21-serial"), (self._physics_loop, "s21-physics")):
            t = threading.Thread(target=target, name=name, daemon=True)
            t.start()
            self._threads.append(t)

    def stop(self) -> None:
        self._stop.set()
        for t in self._threads:
            t.join(timeout=1.0)
        self.ser.close()

    # --- serial side

    def _serial_loop(self) -> None:
        body = bytearray()
        in_frame = False
        started = 0.0
        while not self._stop.is_set():
            try:
                data = self.ser.read(1)
                if data and self.ser.in_waiting:
                    data += self.ser.read(self.ser.in_waiting)
            except serial.SerialException as e:
                self.log(f"serial error: {e}")
                return
            now = time.monotonic()
            if in_frame and not data and now - started > FRAME_TIMEOUT_S:
                self.log(f"incomplete frame dropped: {body.hex(' ')}")
                in_frame = False
            for b in data:
                if not in_frame:
                    if b == STX:
                        in_frame, started = True, now
                        body.clear()
                    elif b != ACK:  # ACK = host confirms our last reply
                        self.stats["noise"] += 1
                        if self.verbose:
                            self.log(f"   ignored byte {b:02X} outside a frame")
                    continue
                if b == ETX:
                    in_frame = False
                    self._handle(bytes(body))
                elif b == STX:      # never inside a valid frame: start over
                    body.clear()
                    started = now
                else:
                    body.append(b)
                    if len(body) > MAX_FRAME_BODY:
                        self.stats["noise"] += 1
                        in_frame = False

    def _send(self, data: bytes) -> None:
        self.ser.write(data)
        self.ser.flush()

    def _handle(self, body: bytes) -> None:
        if self.verbose:
            self.log(f">> {_show(body)}")
        if len(body) < 3:
            self._nak("frame too short")
            return
        if checksum(body[:-1]) != body[-1]:
            self.stats["bad_checksum"] += 1
            self._nak(f"bad checksum {body[-1]:02X}, expected {checksum(body[:-1]):02X}")
            return
        cmd = body[:2].decode("latin-1")
        payload = body[2:-1]

        with self.lock:
            if self.silent:
                return
            now = time.monotonic()
            if now - self._last_frame > 10.0:
                self.log("receiving frames from DaiBee")
            self._last_frame = now
            self.stats["frames"] += 1

            if cmd in self.disabled:
                self._nak(f"{cmd} disabled")
                return
            if cmd[0] in "FR":
                reply = self._reply(cmd)
                if reply is None:
                    self._nak(f"unknown query {cmd}")
                    return
                frame = build_frame(reply[0], reply[1])
            elif cmd[0] == "D":
                error = self._apply(cmd, payload)
                if error:
                    self._nak(error)
                    return
                frame = None
            else:
                self._nak(f"unknown command {cmd}")
                return

        self._send(bytes([ACK]))
        if frame is not None:
            time.sleep(self.reply_delay)
            self._send(frame)
            if self.verbose:
                self.log(f"<< {_show(frame[1:-1])}")

    def _nak(self, why: str) -> None:
        self.stats["nak"] += 1
        self._send(bytes([NAK]))
        self.log(f"   NAK: {why}")

    def _reply(self, cmd: str) -> tuple[bytes, bytes] | None:
        ac = self.ac
        if cmd == "F1":
            # Dry mode reports no setpoint (0x80); quiet reads back as auto (only RG shows it).
            sp = 0x80 if ac.mode == "dry" else encode_setpoint(ac.setpoint)
            fan = FAN_TO_CHAR["auto" if ac.fan == "quiet" else ac.fan]
            return b"G1", (b"1" if ac.power else b"0") + ac.g1_mode() + bytes([sp]) + fan
        if cmd == "F5":
            swinging = ac.swing_v or ac.swing_h
            return b"G5", SWING_TO_CHAR[(ac.swing_v, ac.swing_h)] + (b"?" if swinging else b"0") + b"0" + b"\x80"
        if cmd == "F6":
            return b"G6", bytes(ac.g6)
        if cmd == "F7":
            return b"G7", bytes(ac.g7[:2]) + b"AG"
        if cmd == "F9":
            return b"G9", bytes([encode_g9_temp(ac.room), encode_g9_temp(ac.outdoor), 0xFF, 0x30])
        if cmd == "RH":
            return b"SH", encode_temp(ac.room)
        if cmd == "Ra":
            return b"Sa", encode_temp(ac.outdoor)
        if cmd == "RI":
            return b"SI", encode_temp(ac.coil)
        if cmd == "Rd":
            return b"Sd", encode_hz(ac.compressor_hz)
        if cmd == "RG":
            return b"SG", FAN_TO_CHAR[ac.fan]
        return None

    def _apply(self, cmd: str, p: bytes) -> str | None:
        """Apply a D command. Returns an error text (-> NAK) or None (-> ACK)."""
        ac = self.ac
        if cmd not in WRITES:
            return f"unknown write {cmd}"
        if len(p) != 4:
            return f"{cmd} needs 4 payload bytes, got {len(p)}"

        if cmd == "D1":
            if p[0] not in (ord("0"), ord("1")):
                return f"D1 power byte {p[0]:02X}"
            if p[1] not in CHAR_TO_MODE:
                return f"D1 mode byte {p[1]:02X}"
            setpoint = decode_setpoint(p[2])
            if setpoint is None or not SETPOINT_MIN <= setpoint <= SETPOINT_MAX:
                return f"D1 setpoint byte {p[2]:02X}"
            if p[3] not in CHAR_TO_FAN:
                return f"D1 fan byte {p[3]:02X}"
            ac.power = p[0] == ord("1")
            ac.mode = CHAR_TO_MODE[p[1]]
            ac.setpoint = setpoint
            ac.fan = CHAR_TO_FAN[p[3]]
            self.log(f"DaiBee -> D1: power {'on' if ac.power else 'off'}, {ac.mode}, "
                     f"{ac.setpoint:.1f} C, fan {ac.fan}")
        elif cmd == "D5":
            if p[0] not in CHAR_TO_SWING:
                return f"D5 swing byte {p[0]:02X}"
            ac.swing_v, ac.swing_h = CHAR_TO_SWING[p[0]]
            self.log(f"DaiBee -> D5: swing vertical {'on' if ac.swing_v else 'off'}, "
                     f"horizontal {'on' if ac.swing_h else 'off'}")
        elif cmd == "D6":
            ac.g6[:] = p
            self.log(f"DaiBee -> D6: powerful {'on' if ac.powerful else 'off'}")
        elif cmd == "D7":
            ac.g7[:2] = p[:2]
            self.log(f"DaiBee -> D7: econo {'on' if ac.econo else 'off'}")
        return None

    # --- a very rough room model, so temperatures and compressor move

    def _physics_loop(self) -> None:
        while not self._stop.wait(1.0):
            if self.drift:
                with self.lock:
                    self.step(1.0)

    def step(self, dt: float) -> None:
        ac = self.ac
        if ac.power and ac.mode == "auto":
            if ac.room > ac.setpoint + 0.5:
                ac.auto_action = b"0"
            elif ac.room < ac.setpoint - 0.5:
                ac.auto_action = b"7"
        cooling = ac.power and (ac.mode in ("cool", "dry") or (ac.mode == "auto" and ac.auto_action == b"0"))
        heating = ac.power and (ac.mode == "heat" or (ac.mode == "auto" and ac.auto_action == b"7"))
        diff = ac.room - ac.setpoint
        if cooling and diff > 0:
            rate = 0.10 if ac.powerful else 0.05
            ac.room -= min(diff, rate * dt)
            ac.coil = 12.0
            ac.compressor_hz = 90 if ac.powerful else int(max(20, min(80, 20 + 20 * diff)))
        elif heating and diff < 0:
            rate = 0.10 if ac.powerful else 0.05
            ac.room += min(-diff, rate * dt)
            ac.coil = 42.0
            ac.compressor_hz = 90 if ac.powerful else int(max(20, min(80, 20 - 20 * diff)))
        else:
            ac.compressor_hz = 0
            ac.room += (ac.outdoor - ac.room) * 0.002 * dt
            ac.coil += (ac.room - ac.coil) * 0.1 * dt


def _show(raw: bytes) -> str:
    text = "".join(chr(b) if 0x20 <= b < 0x7F else "." for b in raw)
    return f"{raw.hex(' ')}  {text}"


# --- console -----------------------------------------------------------------------

HELP = """\
commands (changes act like the IR remote; DaiBee picks them up on its next poll):
  status                          show the simulated unit
  power on|off                    mode auto|dry|cool|heat|fan
  set <C>                         setpoint 18.0 .. 30.0 in 0.5 steps
  fan auto|quiet|1|2|3|4|5        swing off|v|h|both
  powerful on|off                 econo on|off
  room <C>   outdoor <C>   coil <C>   hz <n>       sensor values
  drift on|off                    room model on/off (off = values stay as set)
  disable <cmd>...                answer e.g. RH Ra with NAK (unit without them)
  enable <cmd>...                 answer them again
  silent on|off                   unit stops / resumes answering (DaiBee goes offline)
  verbose on|off                  show every frame
  stats                           frame counters
  quit
"""


def _on_off(word: str) -> bool:
    if word in ("on", "1", "yes"):
        return True
    if word in ("off", "0", "no"):
        return False
    raise ValueError("expected on or off")


def run_command(sim: Simulator, line: str) -> bool:
    """Execute one console line. Returns False to quit."""
    words = line.split()
    if not words:
        return True
    cmd, args = words[0].lower(), words[1:]
    ac = sim.ac
    try:
        with sim.lock:
            if cmd in ("quit", "exit", "q"):
                return False
            elif cmd in ("help", "?"):
                print(HELP, end="")
            elif cmd == "status":
                print(ac.describe())
                if sim.disabled:
                    print("  disabled: " + " ".join(sorted(sim.disabled)))
                if sim.silent:
                    print("  silent: unit does not answer")
            elif cmd == "stats":
                print(", ".join(f"{k} {v}" for k, v in sim.stats.items()))
            elif cmd == "power":
                ac.power = _on_off(args[0])
            elif cmd == "mode":
                if args[0] not in ("auto", "dry", "cool", "heat", "fan"):
                    raise ValueError("mode is auto, dry, cool, heat or fan")
                ac.mode = args[0]
            elif cmd == "set":
                v = float(args[0])
                if not SETPOINT_MIN <= v <= SETPOINT_MAX or v * 2 != int(v * 2):
                    raise ValueError("setpoint is 18.0 .. 30.0 in 0.5 steps")
                ac.setpoint = v
            elif cmd == "fan":
                if args[0] not in FANS:
                    raise ValueError("fan is auto, quiet or 1..5")
                ac.fan = args[0]
            elif cmd == "swing":
                table = {"off": (False, False), "v": (True, False), "h": (False, True), "both": (True, True)}
                if args[0] not in table:
                    raise ValueError("swing is off, v, h or both")
                ac.swing_v, ac.swing_h = table[args[0]]
            elif cmd == "powerful":
                ac.powerful = _on_off(args[0])
            elif cmd == "econo":
                ac.econo = _on_off(args[0])
            elif cmd in ("room", "outdoor", "coil"):
                v = float(args[0])
                if not -99.9 <= v <= 99.9:
                    raise ValueError("temperature is -99.9 .. 99.9")
                setattr(ac, cmd, v)
            elif cmd == "hz":
                v = int(args[0])
                if not 0 <= v <= 999:
                    raise ValueError("hz is 0 .. 999")
                ac.compressor_hz = v
            elif cmd == "drift":
                sim.drift = _on_off(args[0])
            elif cmd in ("disable", "enable"):
                codes = [a for a in args]
                bad = [c for c in codes if c not in QUERIES + WRITES]
                if not codes or bad:
                    raise ValueError("known commands: " + " ".join(QUERIES + WRITES))
                if cmd == "disable":
                    sim.disabled.update(codes)
                else:
                    sim.disabled.difference_update(codes)
            elif cmd == "silent":
                sim.silent = _on_off(args[0])
            elif cmd == "verbose":
                sim.verbose = _on_off(args[0])
            else:
                print("unknown command, type help")
                return True
    except IndexError:
        print("missing value, type help")
    except ValueError as e:
        print(e)
    return True


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Daikin S21 indoor unit simulator for testing DaiBee.")
    ap.add_argument("port", nargs="?", help="serial port, e.g. COM6 or /dev/ttyUSB0")
    ap.add_argument("--list", action="store_true", help="list serial ports and exit")
    ap.add_argument("-v", "--verbose", action="store_true", help="show every frame")
    ap.add_argument("--no-drift", action="store_true", help="keep temperatures fixed")
    ap.add_argument("--disable", default="", help="comma separated commands to NAK, e.g. RH,Ra")
    ap.add_argument("--room", type=float, default=26.0, help="room temperature (default 26.0)")
    ap.add_argument("--outdoor", type=float, default=31.0, help="outdoor temperature (default 31.0)")
    ap.add_argument("--reply-delay", type=float, default=20, help="ms between ACK and reply (default 20)")
    args = ap.parse_args(argv)

    if args.list or not args.port:
        ports = list(serial.tools.list_ports.comports())
        for p in ports:
            print(f"{p.device:15} {p.description}  [{p.hwid}]")
        if not ports:
            print("no serial ports found")
        return 0 if args.list else 2

    disabled = [c for c in args.disable.split(",") if c]
    unknown = [c for c in disabled if c not in QUERIES + WRITES]
    if unknown:
        ap.error("unknown command in --disable: " + ",".join(unknown))

    try:
        sim = Simulator(args.port, verbose=args.verbose, drift=not args.no_drift,
                        reply_delay=args.reply_delay / 1000.0)
    except serial.SerialException as e:
        print(f"cannot open {args.port}: {e}")
        return 1
    sim.ac.room = sim.ac.coil = args.room
    sim.ac.outdoor = args.outdoor
    sim.disabled.update(disabled)
    sim.start()

    print(f"S21 simulator on {args.port} (2400 8E2). Type help for commands.")
    print(sim.ac.describe())
    try:
        while True:
            try:
                line = input("s21> ")
            except EOFError:
                break
            if not run_command(sim, line):
                break
    except KeyboardInterrupt:
        print()
    finally:
        sim.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
