"""Write ../lib/DaiBee.kicad_sym (KiCad 7 format) with the two custom symbols.

Espressif's official symbols are in KiCad 9 format, which KiCad 7 can't read,
and the stock TPS54202 symbol uses a different package, so both are drawn here
from the datasheet pin tables.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "lib", "DaiBee.kicad_sym")

FONT = "(effects (font (size 1.27 1.27)))"


def pin(num, name, etype, x, y, angle, hide=False, length=2.54):
    h = " hide" if hide else ""
    return (f'      (pin {etype} line (at {x:g} {y:g} {angle}) (length {length:g}){h}\n'
            f'        (name "{name}" {FONT})\n'
            f'        (number "{num}" {FONT}))\n')


def symbol(name, ref, value, footprint, datasheet, desc, w, top, bottom, pins):
    s = [f'  (symbol "{name}" (pin_names (offset 1.016)) (in_bom yes) (on_board yes)\n',
         f'    (property "Reference" "{ref}" (id 0) (at {-w:g} {top + 2.54:g} 0)\n'
         f'      (effects (font (size 1.27 1.27)) (justify left)))\n',
         f'    (property "Value" "{value}" (id 1) (at {-w:g} {bottom - 2.54:g} 0)\n'
         f'      (effects (font (size 1.27 1.27)) (justify left)))\n',
         f'    (property "Footprint" "{footprint}" (id 2) (at 0 0 0)\n'
         f'      (effects (font (size 1.27 1.27)) hide))\n',
         f'    (property "Datasheet" "{datasheet}" (id 3) (at 0 0 0)\n'
         f'      (effects (font (size 1.27 1.27)) hide))\n',
         f'    (property "ki_description" "{desc}" (id 4) (at 0 0 0)\n'
         f'      (effects (font (size 1.27 1.27)) hide))\n',
         f'    (symbol "{name}_0_1"\n'
         f'      (rectangle (start {-w:g} {top:g}) (end {w:g} {bottom:g})\n'
         f'        (stroke (width 0.254) (type default)) (fill (type background))))\n',
         f'    (symbol "{name}_1_1"\n']
    s += pins
    s.append('    )\n  )\n')
    return "".join(s)


def esp32c6():
    w = 12.7
    pins = []
    left = [("3", "3V3", "power_in"), ("8", "EN", "input"),
            ("23", "IO9/BOOT", "bidirectional"), ("22", "IO8", "bidirectional"),
            ("20", "IO15", "bidirectional"), ("30", "RXD0/IO17", "bidirectional"),
            ("31", "TXD0/IO16", "bidirectional")]
    right = [("19", "IO14", "bidirectional"), ("24", "IO18", "bidirectional"),
             ("15", "IO6", "bidirectional"), ("17", "IO12/USB_D-", "bidirectional"),
             ("18", "IO13/USB_D+", "bidirectional"), ("12", "IO0", "bidirectional"),
             ("13", "IO1", "bidirectional"), ("5", "IO2", "bidirectional"),
             ("6", "IO3", "bidirectional"), ("9", "IO4/MTMS", "bidirectional"),
             ("10", "IO5/MTDI", "bidirectional"), ("16", "IO7", "bidirectional"),
             ("25", "IO19", "bidirectional"), ("26", "IO20", "bidirectional"),
             ("27", "IO21", "bidirectional"), ("28", "IO22", "bidirectional"),
             ("29", "IO23", "bidirectional")]
    top = 2.54 * (len(right) // 2 + 1)
    y = top - 2.54
    for n, nm, t in left:
        pins.append(pin(n, nm, t, -w - 2.54, y, 0))
        y -= 2.54
    y = top - 2.54
    for n, nm, t in right:
        pins.append(pin(n, nm, t, w + 2.54, y, 180))
        y -= 2.54
    bottom = y - 2.54
    # All GND pins share one connection point; only the first one is visible.
    gnds = ["1", "2", "11", "14"] + [str(i) for i in range(36, 54)]
    for i, n in enumerate(gnds):
        pins.append(pin(n, "GND", "power_in", 0, bottom - 2.54, 90, hide=i > 0))
    for n in ["4", "7", "21", "32", "33", "34", "35"]:
        pins.append(pin(n, "NC", "no_connect", -w, bottom + 2.54, 0, hide=True, length=0))
    return symbol("ESP32-C6-MINI-1", "U", "ESP32-C6-MINI-1", "Espressif:ESP32-C6-MINI-1",
                  "https://documentation.espressif.com/esp32-c6-mini-1_mini-1u_datasheet_en.pdf",
                  "ESP32-C6 module, Wi-Fi 6 + BLE + 802.15.4, PCB antenna", w, top, bottom, pins)


def tps54202h():
    w = 7.62
    top, bottom = 5.08, -5.08
    pins = [pin("3", "VIN", "power_in", -w - 2.54, 2.54, 0),
            pin("5", "EN", "input", -w - 2.54, -2.54, 0),
            pin("6", "BOOT", "passive", w + 2.54, 2.54, 180),
            pin("2", "SW", "output", w + 2.54, 0, 180),
            pin("4", "FB", "input", w + 2.54, -2.54, 180),
            pin("1", "GND", "power_in", 0, bottom - 2.54, 90)]
    return symbol("TPS54202H", "U", "TPS54202H", "Package_TO_SOT_SMD:TSOT-23-6",
                  "https://www.ti.com/lit/ds/symlink/tps54202h.pdf",
                  "4.5-28 V input, 2 A synchronous buck, TSOT-23-6", w, top, bottom, pins)


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w") as f:
        f.write("(kicad_symbol_lib (version 20220914) (generator kicad_symbol_editor)\n")
        f.write(esp32c6())
        f.write(tps54202h())
        f.write(")\n")
    print("wrote", os.path.normpath(OUT))


if __name__ == "__main__":
    main()
