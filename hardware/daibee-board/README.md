# DaiBee board v1.0

A single board that replaces the dev-board setup (ESP32-H2 dev kit + level
shifter module + buck converter): it plugs into the unit's **CN_S21** socket
with a 1:1 cable, powers itself from the S21 port and joins ZHA as a Zigbee
router.

![top](docs/top.png)

| | |
|---|---|
| Size | 52 x 22 mm, 2 layers, 1.6 mm |
| Height | 4.2 mm above the board (S21 connector), THT pins 3.2 mm below (trim to <= 1.8 mm for the case) |
| Case | 57.7 x 27.7 x 10.0 mm, [case/](case/) (OpenSCAD source + STL) |
| Module | ESP32-C6-MINI-1-N4 (Zigbee; Wi-Fi and BLE stay off) |
| Power | S21 pin 4 (12-14 V, default) or pin 1 (5 V, JP1), or USB-C; TPS54202H buck to 3.3 V |
| S21 interface | two BSS138 open-drain stages, inverting, as on Faikout; ESD diodes on both lines |
| USB-C | flashing and logs (built-in USB-Serial/JTAG), bench power |
| Buttons / LEDs | BOOT (pair, factory reset), PWR LED, STATUS LED (IO6, for later firmware) |

Why ESP32-C6 and not ESP32-H2 like the dev boards: in December 2026 JLCPCB had
no ESP32-H2-MINI-1 in stock, but thousands of C6 modules. Both use the same
802.15.4 radio and the same Espressif Zigbee stack; the firmware builds for
both. The footprint is identical, so a later board could use an H2 module
with only different GPIO numbers.

## Files

| Path | What |
|---|---|
| `daibee-board.kicad_pro/.kicad_sch/.kicad_pcb` | KiCad 7 project (opens in KiCad 7, 8 and 9) |
| `production/daibee-board-gerbers.zip` | Gerbers and drill files for JLCPCB |
| `production/daibee-board-bom.csv` | BOM with LCSC part numbers |
| `production/daibee-board-cpl.csv` | Placement file (rotations corrected for JLCPCB) |
| `docs/` | Schematic PDF, assembly drawing, renders, STEP model of the assembled board |
| `case/` | 3D-printable case (base + lid) |
| `gen/` | Generator: `design.py` is the single source of truth for parts and nets |
| `lib/` | Custom symbols, Espressif footprint and 3D model |

## Ordering at JLCPCB

1. **PCB:** upload `production/daibee-board-gerbers.zip`. Defaults are fine:
   2 layers, 1.6 mm, FR4, any colour, HASL lead-free. 5 pieces.
2. **PCB Assembly:** switch it on, *Economic*, *Top side*, quantity 5 (or 2+).
   Tooling holes: "Added by JLCPCB".
3. Upload `daibee-board-bom.csv` and `daibee-board-cpl.csv`.
4. **Parts check:** all 23 lines should match. Important ones:
   - U1 ESP32-C6-MINI-1-N4 **C5736265** (alternative: -H4, C6553337)
   - U2 TPS54202HDDCR C527684, L1 SMNR4020-10UH C135263
   - J1 S5B-EH **C265103** is through-hole: tick it if JLCPCB offers THT
     assembly, otherwise leave it out and solder it yourself (5 pins).
   - R17 is intentionally not in the BOM (not fitted).
5. **Placement preview: check the rotations** before paying, especially
   - U1: antenna end at the **left board edge** (the end without parts)
   - U2 and Q1/Q2: pin-1 dot matches the footprint marking
   - D1-D5: cathode bar on the marked side; LEDs D6/D7 the same
   - J2 USB-C: opening at the lower board edge
6. Shipping: DHL Express.

## First flash

The board has no firmware when it arrives. Connect USB-C to a PC:

```
python -m esptool --chip esp32c6 write_flash 0x0 daibee-c6-X.Y.Z-full.bin
```

or use the browser flasher at <https://espressif.github.io/esptool-js/>
(Chrome/Edge, address 0x0). If the port doesn't show up or flashing fails,
hold **BOOT** while plugging in USB-C. After that, updates come over Zigbee
(ZHA offers `daibee-c6-*.zigbee`; it has its own OTA image type, so the H2
dev boards and the C6 boards never get each other's image).

To build it yourself: `tools/ci_build.sh <version> c6` (uses
`boards/daibee-board-c6.defaults`: RX = IO14, TX = IO18, inverted, BOOT = IO9).

## Installation

1. Unit off at the breaker.
2. 1:1 cable from CN_S21 (JST EH 2.5 mm, 5 pins) to J1. Pin 1 is marked on
   the board; the labels 5V/TX/RX/12V/GND are on the bottom side.
3. **Power source (JP1):** by default the board runs from pin 4 (12-14 V).
   If your unit has no voltage on pin 4 but 5 V on pin 1: cut the trace between
   JP1 pads 1 and 2 and bridge pads 2 and 3.
4. **R17:** only if the unit has **no** 5 V on pin 1, fit a 10k 0402 at R17
   (pull-up for the TX line to 3.3 V).
5. Power on: the PWR LED lights. Pair in ZHA (hold BOOT 5 s for a factory reset).

## Pinout

| ESP32-C6 | Function |
|---|---|
| IO14 | S21 RX (from unit pin 2, inverted by Q1) |
| IO18 | S21 TX (to unit pin 3, inverted by Q2) |
| IO9 | BOOT button (strapping, pull-up) |
| IO8, IO15 | strapping, 10k pull-ups |
| IO6 | STATUS LED |
| IO12/IO13 | USB D-/D+ |
| TXD0/RXD0 | test pads on the bottom (UART0) |

## Design notes

- S21 RX: pin 2 drives the BSS138 gate through 1k; a 10k pull-up to 3.3 V
  through a 1N4148 makes open-collector outputs work without back-feeding
  3.3 V from a unit that drives 5 V. Drain to IO14 with a 10k pull-up.
- S21 TX: IO18 drives the gate (10k pull-down keeps the line idle while the
  chip boots), drain to pin 3 with a 10k pull-up to pin 1 (5 V).
- Buck: TPS54202H, 10 uH, 2 x 22 uF, FB 100k/22k (3.30 V), EN pulled up from
  VIN with 510k as in TI's application section. Inputs OR-ed through B5819W
  Schottkys; minimum input is about 4.7 V (5 V minus the diode).
- L1 uses KiCad's Sunlord SWPA4020S land pattern; the SMNR4020-10UH in the
  BOM has the same 4 x 4 mm body (alternative with stock: any 4020 10 uH
  shielded inductor, >= 1 A).
- GND: every GND pad has its own via to the bottom plane (plus stitching vias),
  so the ground does not depend on the autorouter.
- Antenna: module antenna at the board edge, no copper on either layer under
  and beside it (keep-out), GND pour on both layers elsewhere.

**Status: not yet built.** This is the first revision; the schematic, DRC and
netlist checks pass, but nothing has been tested on real hardware yet.

## Regenerating

```
pip install kiutils
FREEROUTING_JAR=/path/to/freerouting-2.1.0.jar gen/build.sh      # full run incl. routing
gen/build.sh --no-route                                            # re-check and re-export only
```

Needs KiCad 7+ (`kicad-cli` and the `pcbnew` Python module), Java and
Freerouting 2.x. Edit `gen/design.py` (parts, nets) or the placement in
`gen/gen_pcb.py`, not the generated KiCad files. Routing is automatic
(Freerouting), so a full run can change the track layout.

## Licenses

Board design: Apache-2.0 like the rest of the repository. The Espressif
footprint and 3D model in `lib/` are from
[espressif/kicad-libraries](https://github.com/espressif/kicad-libraries),
CC-BY-SA 4.0 with the KiCad library exception (see the licence file there).
The S21 interface follows the published
[Faikout](https://github.com/revk/ESP32-Faikin) design (GPL-3.0); the circuit
was redrawn, no design files were copied.
