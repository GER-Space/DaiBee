#!/usr/bin/env python3
"""Listen to or query a Daikin S21 port with a USB-TTL adapter (CH340 etc.).

  python s21sniff.py COM5            listen only, print every frame with time
  python s21sniff.py COM5 --query    act as the controller: send F1 every 2 s

Listen mode: connect adapter GND to S21 pin 5 and adapter RX to the line you
want to see (S21 pin 3 = what DaiBee sends, S21 pin 2 = what the aircon sends).
Do not connect adapter TX.

Query mode (DaiBee data wires unplugged from the aircon): adapter TX -> S21
pin 3, adapter RX -> S21 pin 2, GND -> pin 5. Set the adapter's jumper to 5 V.
A working unit answers ACK (06) and then a G1 frame.

Needs pyserial: pip install pyserial
"""
import argparse
import sys
import time

import serial

STX, ETX, ACK, NAK = 0x02, 0x03, 0x06, 0x15


def checksum(payload: bytes) -> int:
    s = sum(payload) & 0xFF
    return (s + 2) & 0xFF if s in (STX, ETX, ACK, NAK) else s


def frame(cmd: str) -> bytes:
    p = cmd.encode("ascii")
    return bytes([STX]) + p + bytes([checksum(p), ETX])


def describe(buf: bytes) -> str:
    """Hex plus a readable form; marks frames with a wrong checksum."""
    text = " ".join(f"{b:02x}" for b in buf)
    if len(buf) >= 4 and buf[0] == STX and buf[-1] == ETX:
        payload, cs = buf[1:-2], buf[-2]
        ascii_ = "".join(chr(b) if 32 <= b < 127 else "." for b in payload)
        ok = "ok" if checksum(payload) == cs else f"BAD CHECKSUM (want {checksum(payload):02x})"
        return f"{text}   [{ascii_}] {ok}"
    names = {ACK: "ACK", NAK: "NAK"}
    if len(buf) == 1 and buf[0] in names:
        return f"{text}   {names[buf[0]]}"
    return f"{text}   (not a frame: noise, wrong line or wrong level?)"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", help="serial port, e.g. COM5 or /dev/ttyUSB0")
    ap.add_argument("--query", action="store_true", help="send F1 every 2 s and show the answers")
    ap.add_argument("--cmd", default="F1", help="query to send in --query mode (default F1)")
    args = ap.parse_args()

    ser = serial.Serial(args.port, baudrate=2400, bytesize=serial.EIGHTBITS, parity=serial.PARITY_EVEN,
                        stopbits=serial.STOPBITS_TWO, timeout=0.05)
    print(f"{args.port}: 2400 8E2, {'query ' + args.cmd if args.query else 'listening'} (Ctrl+C to stop)")

    buf = bytearray()
    last_rx = time.monotonic()
    next_query = 0.0
    t0 = time.monotonic()
    try:
        while True:
            now = time.monotonic()
            if args.query and now >= next_query:
                f = frame(args.cmd)
                ser.write(f)
                print(f"{now - t0:8.2f}  -> {describe(f)}")
                next_query = now + 2.0
            data = ser.read(64)
            if data:
                buf += data
                last_rx = now
                # Split at frame ends and single ACK/NAK bytes.
                while buf:
                    if buf[0] in (ACK, NAK):
                        print(f"{now - t0:8.2f}  <- {describe(bytes(buf[:1]))}")
                        del buf[:1]
                    elif buf[0] == STX and ETX in buf[1:]:
                        end = buf.index(ETX, 1) + 1
                        print(f"{now - t0:8.2f}  <- {describe(bytes(buf[:end]))}")
                        del buf[:end]
                    elif buf[0] != STX:
                        cut = next((i for i, b in enumerate(buf) if b in (STX, ACK, NAK)), len(buf))
                        print(f"{now - t0:8.2f}  <- {describe(bytes(buf[:cut]))}")
                        del buf[:cut]
                    else:
                        break  # frame not complete yet
            elif buf and now - last_rx > 0.3:
                print(f"{now - t0:8.2f}  <- {describe(bytes(buf))} (incomplete)")
                buf.clear()
    except KeyboardInterrupt:
        return 0


if __name__ == "__main__":
    sys.exit(main())
