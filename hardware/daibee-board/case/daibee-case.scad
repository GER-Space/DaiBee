// DaiBee board case: base tray + lid, print both flat side down, no supports.
// Units: mm. Board coordinates: origin at the board's lower-left corner
// (antenna end left, USB-C on the lower long edge, S21 connector right).
//
// Render: openscad -D part=\"base\" -o base.stl daibee-case.scad
//         openscad -D part=\"lid\"  -o lid.stl  daibee-case.scad

part = "both";          // "base", "lid" or "both" (side by side, for preview)

// --- board ---------------------------------------------------------------
board_l = 52.0;
board_w = 22.0;
board_t = 1.6;
under   = 2.0;          // space under the board: trim J1 pins to <= 1.8 mm
above   = 4.4;          // tallest part: S21 connector, 4.2 mm

// --- case ----------------------------------------------------------------
gap     = 0.25;         // board to wall
wall    = 1.4;
floor_t = 1.0;
lid_t   = 1.0;
skirt   = 1.0;          // lid skirt thickness (outside the base walls)
skirt_h = 2.5;
fit     = 0.2;          // lid skirt to base clearance

in_l = board_l + 2 * gap;
in_w = board_w + 2 * gap;
base_h = floor_t + under + board_t + above;        // top of base walls
out_l = in_l + 2 * wall;
out_w = in_w + 2 * wall;

// board position inside the base
bx = wall + gap;
by = wall + gap;
bz = floor_t + under;                              // board bottom
top = bz + board_t;                                // board top

// --- features in board coordinates ----------------------------------------
// S21 plug: pins y = 6..16 (board), housing about 16 mm wide, opening right end
s21_y = 11.0;  s21_w = 17.0;
// USB-C: centre x = 23.0 on the lower edge, receptacle 9 x 3.3 mm
usb_x = 23.0;  usb_w = 9.8;  usb_h = 3.9;
// BOOT button centre and LEDs (PWR, STATUS)
btn_x = 21.6;  btn_y = 18.8;
leds  = [[26.2, 19.8], [27.8, 19.8]];

$fn = 40;

module rounded_box(l, w, h, r = 1.2) {
    hull() for (x = [r, l - r], y = [r, w - r]) translate([x, y, 0]) cylinder(r = r, h = h);
}

module base() {
    difference() {
        rounded_box(out_l, out_w, base_h);
        // cavity
        translate([wall, wall, floor_t]) cube([in_l, in_w, base_h]);
        // S21 plug opening, right end, from board top upwards
        translate([out_l - wall - 1, by + s21_y - s21_w / 2, top - 0.6])
            cube([wall + 2, s21_w, base_h]);
        // USB-C opening, lower wall
        translate([bx + usb_x - usb_w / 2, -1, top - 0.4]) cube([usb_w, wall + 2, usb_h]);
    }
    // ledges the board rests on (long walls and the antenna end)
    for (y = [wall, out_w - wall - 1.0])
        translate([wall, y, floor_t]) cube([in_l - 9, 1.0, under]);
    translate([wall, wall, floor_t]) cube([1.0, in_w, under]);
}

module lid() {
    // modelled upside down relative to the base: plate at z = 0, skirt and
    // hold-down posts pointing up (print as modelled)
    l = out_l + 2 * (skirt + fit);
    w = out_w + 2 * (skirt + fit);
    ox = skirt + fit;                     // base outline offset inside the lid
    difference() {
        union() {
            rounded_box(l, w, lid_t);
            difference() {
                rounded_box(l, w, lid_t + skirt_h);
                translate([skirt, skirt, -1]) rounded_box(l - 2 * skirt, w - 2 * skirt, lid_t + skirt_h + 2);
            }
        }
        // lid is mirrored in Y when flipped onto the base, so mirror features
        // BOOT: flexure tab (U-slot) with a press nub
        translate([ox + bx + btn_x, ox + by + (board_w - btn_y), 0]) {
            difference() {
                translate([-3.5, -3.5, -1]) cube([7, 7, lid_t + 2]);
                translate([-2.8, -2.8, -2]) cube([5.6, 7, lid_t + 4]);
            }
        }
        // LED windows
        for (p = leds)
            translate([ox + bx + p[0], ox + by + (board_w - p[1]), -1]) cylinder(d = 1.3, h = lid_t + 2);
        // S21 plug and USB openings through the skirt
        translate([l - skirt - 2, ox + by + (board_w - s21_y) - s21_w / 2, -1])
            cube([skirt + 4, s21_w, lid_t + skirt_h + 2]);
        translate([ox + bx + usb_x - usb_w / 2, w - skirt - 2, lid_t])
            cube([usb_w, skirt + 4, skirt_h + 1]);
    }
    // press nub under the BOOT tab: reaches 0.3 mm above the button (1.5 mm)
    translate([ox + bx + btn_x, ox + by + (board_w - btn_y), lid_t])
        cylinder(d = 2.4, h = above - 1.5 - 0.3);
    // hold-down posts on the board corners at the antenna end (no parts there)
    for (y = [0.8, board_w - 0.8])
        translate([ox + bx + 1.2, ox + by + (board_w - y), lid_t]) cylinder(d = 1.8, h = above);
}

if (part == "base") base();
else if (part == "lid") lid();
else {
    base();
    translate([0, out_w + 6, 0]) lid();
}
