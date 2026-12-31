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
| `production/daibee-board-cpl.csv` | Placement file (rotations and positions corrected for JLCPCB) |
| `docs/` | Schematic PDF, assembly drawing, renders, STEP model, KiCad DRC report |
| `case/` | 3D-printable case (base + lid) |
| `gen/` | Generator: `design.py` is the single source of truth for parts and nets |
| `lib/` | Custom symbols, Espressif footprint and 3D model |

## Ordering at JLCPCB

1. **PCB:** upload `production/daibee-board-gerbers.zip`. Defaults are fine:
   2 layers, 1.6 mm, FR4, any colour, HASL lead-free. 5 pieces.
2. **PCB Assembly:** switch it on, **Standard**, *Top side*, quantity 5 (or 2+).
   Economic does not work: JLCPCB marks the ESP32-C6 module "Standard Only".
   Edge rails/fiducials: "Added by JLCPCB" (Standard needs at least
   70 x 70 mm, so the board gets snap-off rails; break them off before
   fitting the case). In the PCB build time, "24 hours (PCBA only)" is free.
3. Upload `daibee-board-bom.csv` and `daibee-board-cpl.csv`.
4. **Parts check:** all 23 lines should match. Important ones:
   - U1 ESP32-C6-MINI-1-N4 **C5736265** (the -H4 alternative C6553337 is
     rarely in stock; -1U variants have an external antenna, don't use them)
   - U2 TPS54202HDDCR C527684, L1 SMNR4020-10UH C135263
   - J1 S5B-EH **C265103** is through-hole; JLCPCB hand-solders it.
   - D6 and D7 share C2286, so JLCPCB shows a "same part" warning and
     leaves them unticked: tick both. Also make sure U1 is ticked.
   - R17 is intentionally not in the BOM (not fitted).
5. **Placement preview: check every part sits on its pads** before paying.
   The CPL corrects the parts that were wrong in the first preview:
   - U1: module body over its pads, antenna end flush with the **left board
     edge** (JLCPCB's origin is the pad-area centre, not the body centre)
   - J1: pins over the five holes, body towards the right edge (JLCPCB's
     origin is the middle pin, KiCad's is pin 1)
   - U2, Q1, Q2: body upright, pin-1 dot at the silkscreen triangle
   - D1-D5: cathode ("-") on the marked side; LEDs D6/D7 cathode down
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
- Production files use the board's lower-left corner as origin, so Gerber,
  drill and CPL coordinates are positive and match each other.
- L1 uses KiCad's Sunlord SWPA4020S land pattern; the SMNR4020-10UH in the
  BOM has the same 4 x 4 mm body (alternative with stock: any 4020 10 uH
  shielded inductor, >= 1 A).
- GND: every GND pad has its own via to the bottom plane (plus stitching vias),
  so the ground does not depend on the autorouter.
- Antenna: module antenna at the board edge, no copper on either layer under
  and beside it (keep-out), GND pour on both layers elsewhere.

### 5 V supply margin (JP1 2-3 or USB)

The TPS54202H needs 4.5 V (recommended minimum; UVLO rising 3.9-4.4 V).
The B5819W drops about 0.3 V at the board's 40-70 mA, so a 5.00 V source
gives about 4.7 V at VIN: 0.2 V above the recommended minimum. If the unit's
pin 1 sags to 4.75 V, VIN is about 4.45 V, at the edge. Below 4.5 V the
regulator runs at 100 % duty and still delivers about VIN - 0.03 V, so 3.3 V
holds, but start-up depends on the UVLO threshold of the individual chip.
That is why pin 4 (12-14 V, lots of margin) is the default: measure pin 1
under load before choosing it. USB has the same margin; it is meant for
flashing and the bench. (A lower-drop diode or ideal-diode circuit would be a
rev 1.1 improvement.)

### Component check against datasheets

| Part | Checked |
|---|---|
| U1 ESP32-C6-MINI-1 | Pin numbers from Espressif's datasheet table 3-1; Espressif's official footprint (pad numbers = datasheet pins). GND 1/2/11/14/36-53, 3V3 3, EN 8, USB 17/18, IO14 19, IO15 20, IO8 22, IO9 23, IO18 24, IO6 15, RXD0/TXD0 30/31 |
| U2 TPS54202H | TSOT-23-6: 1 GND, 2 SW, 3 VIN, 4 FB, 5 EN, 6 BOOT (TI datasheet). VIN max 28 V (S21 12-14 V). FB 100k/22k = 3.30 V. EN 510k from VIN as in TI's application section (EN pin current < 50 uA) |
| Q1/Q2 BSS138 | SOT-23 G-S-D (pins 1-2-3), 50 V, Vth 0.8 V; gate drive 3.3 V or the unit's level |
| D1/D2 B5819W | 40 V 1 A Schottky, pad 1 = cathode (band) |
| D3 1N4148WS, D4/D5 LESD5Z5.0 | 100 V; 5 V stand-off ESD diodes on the 5 V S21 data lines |
| C4 10 uF 25 V X5R | on VIN (max 14 V); effective capacitance at 14 V is about 4-5 uF, fine for the board's < 100 mA |
| C7/C8 22 uF 25 V X5R | at 3.3 V about 15 uF effective each; TI's 44 uF value is for 2 A loads |
| J1 S5B-EH, J2 TYPE-C-31-M-12 | KiCad footprints made for exactly these parts; J1 pin 1 = square pad = S21 pin 1 (1:1 cable) |
| L1 SMNR4020-10UH | 4 x 4 mm, 1.6 A; footprint is the Sunlord SWPA4020S land pattern (same body size) |

Schematic and board come from the same generator, so the table above is the
independent check of `design.py` itself. KiCad's DRC (`docs/drc-report.txt`,
KiCad 7.0.11) and a netlist comparison (schematic vs. design.py, board pads vs.
design.py) cover the rest.

### Bring-up checklist (first boards)

1. Look at the board: rotations as in the JLCPCB preview, no bridges at the
   module pads.
2. USB-C only (nothing on J1): PWR LED on, 3V3 test pad 3.25-3.35 V,
   current from USB below about 100 mA.
3. Flash `daibee-c6-*-full.bin` over USB-C, check the log on the USB serial
   port, pair with ZHA.
4. Antenna: compare RSSI/LQI in ZHA with an H2 dev board at the same spot.
5. S21 on the bench: 12 V on J1 pin 4/5, a USB-TTL adapter (5 V) on pins
   2/3 with `tools/s21sim.py`; "Aircon connected" must turn on.
6. At the unit: measure CN_S21 pins 1 and 4 (unit on) before plugging in.
7. Case: print it, check the S21 plug, USB-C and the BOOT tab.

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
