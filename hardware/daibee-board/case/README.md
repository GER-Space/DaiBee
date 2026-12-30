# DaiBee board case

Two parts, both printed flat side down without supports (PLA or PETG,
0.2 mm layers): `daibee-case-base.stl` and `daibee-case-lid.stl`.

- Outside: 57.7 x 27.7 x 10.0 mm assembled.
- The board rests on ledges 2 mm above the floor: **trim the J1 pins on the
  bottom to 1.8 mm or less**.
- Openings: S21 plug at the right end, USB-C on the long side.
- Lid: a flexible tab with a nub presses the BOOT button; two holes show the
  LEDs; two posts hold the board down at the antenna end.
- Keep the antenna end free of metal and cables when mounting it in the unit.

Change dimensions in `daibee-case.scad` (OpenSCAD) and export again:

```
openscad -D 'part="base"' -o daibee-case-base.stl daibee-case.scad
openscad -D 'part="lid"'  -o daibee-case-lid.stl  daibee-case.scad
```
