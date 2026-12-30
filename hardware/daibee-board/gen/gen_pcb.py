"""Generate ../daibee-board.kicad_pcb from design.py and the placement below.

Steps: outline, footprints with nets, antenna keep-out, then (route.py) export
to Specctra DSN, autoroute with Freerouting, read the session back, pour GND
on both layers and run DRC.
"""
import json
import os
import sys

import pcbnew

import design

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
PROJECT = "daibee-board"
PCB = os.path.join(ROOT, PROJECT + ".kicad_pcb")

# Board: X0..X0+W, Y0..Y0+H (mm). KiCad likes the board away from 0,0.
X0, Y0 = 100.0, 100.0
W, H = 52.0, 22.0

# Antenna keep-out: no copper on any layer from the left edge to here.
ANT_X = X0 + 5.5

# ref: (x, y, rotation, side)  -- absolute mm; side "F" or "B"
PLACE = {
    # MCU, antenna to the left board edge. Right end pins: IO9 y107.0, IO8 107.8,
    # IO18 (TX) 106.2, IO15 109.4, IO14 (RX) 110.2, USB D+ 111.0, D- 111.8, IO6 113.4
    "U1": (108.3, 111.0, 90, "F"),
    "C2": (108.6, 119.0, 0, "F"),
    "C1": (111.4, 119.4, 0, "F"),
    "R1": (113.7, 119.4, 90, "F"),
    "C3": (115.0, 119.4, 90, "F"),
    # Strapping pull-ups at the module's IO end
    "R2": (119.2, 107.2, 180, "F"),
    "R3": (119.2, 108.6, 180, "F"),
    "R4": (119.2, 110.0, 180, "F"),
    # BOOT button at the top edge
    "SW1": (121.6, 103.2, 0, "F"),
    # LEDs at the top edge, next to the button
    "D6": (126.2, 102.2, 90, "F"),
    "D7": (127.8, 102.2, 90, "F"),
    "R5": (126.2, 105.2, 90, "F"),
    "R6": (127.8, 105.2, 90, "F"),
    # USB-C at the bottom edge, opening down
    "J2": (123.0, 118.1, 0, "F"),
    "R7": (121.8, 111.4, 90, "F"),
    "R8": (124.9, 111.4, 90, "F"),
    "D2": (129.6, 111.8, 270, "F"),
    # Buck, top right
    "L1": (131.4, 102.8, 180, "F"),
    "U2": (136.2, 103.7, 0, "F"),
    "C6": (136.2, 101.0, 180, "F"),
    "C4": (135.9, 106.6, 0, "F"),
    "C5": (133.3, 107.0, 90, "F"),
    "R9": (140.9, 102.8, 90, "F"),
    "R10": (140.6, 106.4, 90, "F"),
    "R11": (141.8, 106.4, 90, "F"),
    "C7": (129.4, 107.0, 90, "F"),
    "C8": (131.5, 107.0, 90, "F"),
    "D1": (137.0, 109.1, 180, "F"),
    # S21 interface, next to J1
    "D4": (141.6, 108.8, 90, "F"),
    "R12": (133.4, 111.4, 0, "F"),
    "D3": (136.8, 111.4, 0, "F"),
    "R13": (136.8, 113.0, 0, "F"),
    "Q1": (133.8, 114.3, 0, "F"),
    "R14": (131.3, 114.6, 90, "F"),
    "Q2": (137.0, 118.0, 0, "F"),
    "R15": (134.2, 118.0, 90, "F"),
    "R16": (141.6, 116.6, 90, "F"),
    "R17": (141.6, 120.0, 90, "F"),
    "D5": (136.6, 120.8, 0, "F"),
    # S21 connector, cable exits at the right edge
    "J1": (144.8, 106.0, 270, "F"),
    # Bottom side: solder jumper and test pads (no assembly needed)
    "JP1": (142.2, 112.6, 90, "B"),
    "TP1": (110.0, 102.6, 0, "B"),
    "TP2": (112.6, 102.6, 0, "B"),
    "TP3": (115.2, 102.6, 0, "B"),
    "TP4": (110.0, 119.6, 0, "B"),
    "TP5": (112.6, 119.6, 0, "B"),
}

# Net classes (mm): width, clearance
POWER_NETS = ["+3V3", "VIN", "VBUS", "VSEL", "S21_12V", "S21_5V", "SW"]


def mm(v):
    return pcbnew.FromMM(v)


def pt(x, y):
    return pcbnew.VECTOR2I(mm(x), mm(y))


def fp_lib_path(lib):
    if lib == "Espressif":
        return os.path.join(ROOT, "lib", "Espressif.pretty")
    return f"/usr/share/kicad/footprints/{lib}.pretty"


def add_outline(board):
    r = 1.0  # corner radius
    x1, y1, x2, y2 = X0, Y0, X0 + W, Y0 + H
    segs = [((x1 + r, y1), (x2 - r, y1)), ((x2, y1 + r), (x2, y2 - r)),
            ((x2 - r, y2), (x1 + r, y2)), ((x1, y2 - r), (x1, y1 + r))]
    for a, b in segs:
        s = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_SEGMENT)
        s.SetStart(pt(*a)); s.SetEnd(pt(*b))
        s.SetLayer(pcbnew.Edge_Cuts); s.SetWidth(mm(0.1))
        board.Add(s)
    for cx, cy, sx, sy in [(x1 + r, y1 + r, x1, y1 + r), (x2 - r, y1 + r, x2 - r, y1),
                           (x2 - r, y2 - r, x2, y2 - r), (x1 + r, y2 - r, x1 + r, y2)]:
        a = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_ARC)
        a.SetCenter(pt(cx, cy)); a.SetStart(pt(sx, sy))
        a.SetArcAngleAndEnd(pcbnew.EDA_ANGLE(90, pcbnew.DEGREES_T))
        a.SetLayer(pcbnew.Edge_Cuts); a.SetWidth(mm(0.1))
        board.Add(a)


def add_keepout(board):
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowCopperPour(True)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowPads(True)
    z.SetDoNotAllowFootprints(False)
    ls = pcbnew.LSET()
    ls.AddLayer(pcbnew.F_Cu); ls.AddLayer(pcbnew.B_Cu)
    z.SetLayerSet(ls)
    z.SetZoneName("antenna keep-out")
    o = z.Outline()
    o.NewOutline()
    for x, y in [(X0 - 1, Y0 - 1), (ANT_X, Y0 - 1), (ANT_X, Y0 + H + 1), (X0 - 1, Y0 + H + 1)]:
        o.Append(mm(x), mm(y))
    board.Add(z)


def add_edge_ring(board, width=0.35):
    """Keep tracks and vias away from the board edge (the router ignores
    KiCad's edge clearance rule)."""
    z = pcbnew.ZONE(board)
    z.SetIsRuleArea(True)
    z.SetDoNotAllowCopperPour(False)
    z.SetDoNotAllowTracks(True)
    z.SetDoNotAllowVias(True)
    z.SetDoNotAllowPads(False)
    z.SetDoNotAllowFootprints(False)
    ls = pcbnew.LSET()
    ls.AddLayer(pcbnew.F_Cu); ls.AddLayer(pcbnew.B_Cu)
    z.SetLayerSet(ls)
    z.SetZoneName("edge clearance")
    o = z.Outline()
    o.NewOutline()
    for x, y in [(X0 - 1, Y0 - 1), (X0 + W + 1, Y0 - 1), (X0 + W + 1, Y0 + H + 1), (X0 - 1, Y0 + H + 1)]:
        o.Append(mm(x), mm(y))
    o.NewHole()
    for x, y in [(X0 + width, Y0 + width), (X0 + W - width, Y0 + width),
                 (X0 + W - width, Y0 + H - width), (X0 + width, Y0 + H - width)]:
        o.Append(mm(x), mm(y), 0, 0)
    board.Add(z)


# Silkscreen labels: (text, x, y, size, rotation, layer)
LABELS = [
    ("DaiBee", 131.0, 120.9, 1.0, 0, "F"),
    ("BOOT", 121.6, 106.6, 0.8, 0, "F"),
    ("P", 126.2, 107.0, 0.8, 0, "F"),
    ("S", 127.8, 107.0, 0.8, 0, "F"),
    ("5V", 147.0, 106.0, 0.8, 0, "B"),
    ("TX", 147.0, 108.5, 0.8, 0, "B"),
    ("RX", 147.0, 111.0, 0.8, 0, "B"),
    ("12V", 147.2, 113.5, 0.8, 0, "B"),
    ("GND", 147.3, 116.0, 0.8, 0, "B"),
    ("S21", 147.5, 120.9, 0.8, 0, "B"),
    ("DaiBee v1.0  ESP32-C6", 126.0, 120.9, 0.8, 0, "B"),
    ("TX0 RX0 GND", 112.6, 104.4, 0.8, 0, "B"),
    ("3V3 EN", 111.3, 117.8, 0.8, 0, "B"),
    ("JP1 1-2: 12V pin4, 2-3: 5V pin1", 128.0, 101.0, 0.8, 0, "B"),
]


def add_labels(board):
    for text, x, y, size, rot, side in LABELS:
        t = pcbnew.PCB_TEXT(board)
        t.SetText(text)
        t.SetPosition(pt(x, y))
        t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(max(0.12, size * 0.15)))
        t.SetTextAngle(pcbnew.EDA_ANGLE(rot, pcbnew.DEGREES_T))
        if side == "B":
            t.SetLayer(pcbnew.B_SilkS)
            t.SetMirrored(True)
        else:
            t.SetLayer(pcbnew.F_SilkS)
        board.Add(t)


def add_gnd_fanout(board):
    """Give every GND SMD pad (except the module's) a short track to its own
    via, so GND reaches the bottom plane without relying on the router.
    Several directions are tried; the first spot that keeps clear of all
    other-net pads, other vias, big parts and the board edge wins. The
    module's GND pads connect through the top pour and its thermal-pad vias."""
    gnd = board.GetNetsByName()["GND"]
    clear = mm(0.3 + 0.2)          # via radius + clearance
    no_go = []
    for fp in board.GetFootprints():
        if fp.GetReference() in ("U1", "SW1", "J2", "L1", "J1"):
            bb = fp.GetCourtyard(pcbnew.F_CrtYd).BBox()
            no_go.append(bb)
    others = [p for p in board.GetPads() if p.GetNetname() != "GND"]
    vias = []

    def free(pos):
        x, y = pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)
        if not (ANT_X + 0.8 < x < X0 + W - 0.8 and Y0 + 0.8 < y < Y0 + H - 0.8):
            return False
        for bb in no_go:
            if bb.Contains(pos):
                return False
        for p in others:
            bb = p.GetBoundingBox()
            bb.Inflate(clear)
            if bb.Contains(pos):
                return False
        return all((pos.x - v.x) ** 2 + (pos.y - v.y) ** 2 >= mm(0.9) ** 2 for v in vias)

    def put_via(pos):
        v = pcbnew.PCB_VIA(board)
        v.SetPosition(pos); v.SetWidth(mm(0.6)); v.SetDrill(mm(0.3))
        v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu); v.SetNet(gnd); v.SetLocked(True)
        board.Add(v)
        vias.append(pos)

    n, failed = 0, []
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        if ref == "U1" or fp.GetLayer() != pcbnew.F_Cu:
            continue
        c = fp.GetPosition()
        for pad in fp.Pads():
            if pad.GetNetname() != "GND" or pad.GetAttribute() != pcbnew.PAD_ATTRIB_SMD:
                continue
            p = pad.GetPosition()
            ox, oy = p.x - c.x, p.y - c.y
            if ref == "J2":
                ox, oy = 0, -1
            if abs(ox) >= abs(oy):
                out = ((1 if ox >= 0 else -1), 0)
            else:
                out = (0, (1 if oy >= 0 else -1))
            side = (out[1], out[0])
            dirs = [out, side, (-side[0], -side[1])]
            bb = pad.GetBoundingBox()
            done = False
            for dx, dy in dirs:
                half = (bb.GetWidth() if dx else bb.GetHeight()) / 2
                for extra in (0.55, 0.75, 1.0):
                    pos = pcbnew.VECTOR2I(int(p.x + dx * (half + mm(extra))),
                                          int(p.y + dy * (half + mm(extra))))
                    if free(pos):
                        t = pcbnew.PCB_TRACK(board)
                        t.SetStart(p); t.SetEnd(pos); t.SetWidth(mm(0.3))
                        t.SetLayer(pcbnew.F_Cu); t.SetNet(gnd); t.SetLocked(True)
                        board.Add(t)
                        put_via(pos)
                        n += 1
                        done = True
                        break
                if done:
                    break
            if not done:
                failed.append(f"{ref}.{pad.GetNumber()}")
    # Module edge GND pads: the pour can't get between the 0.8 mm pitch pads,
    # so tie them with tracks (in module coordinates, antenna = -y) and give
    # them vias just inside the pad ring (tented, under the module body).
    u1 = board.FindFootprintByReference("U1")
    cx, cy = pcbnew.ToMM(u1.GetPosition().x), pcbnew.ToMM(u1.GetPosition().y)
    assert u1.GetOrientationDegrees() == 90

    def m2b(nx, ny):                  # module -> board coordinates (rot 90)
        return pcbnew.VECTOR2I(mm(cx + ny), mm(cy - nx))

    def track(a, b, w=0.3):
        t = pcbnew.PCB_TRACK(board)
        t.SetStart(m2b(*a)); t.SetEnd(m2b(*b)); t.SetWidth(mm(w))
        t.SetLayer(pcbnew.F_Cu); t.SetNet(gnd); t.SetLocked(True)
        board.Add(t)

    row = [(-5.95, -2.25), (-4.8, -2.2), (4.8, -2.2), (5.95, -2.25)]   # pads 53, 48..36, 50
    for a, b in zip(row, row[1:]):
        track(a, b)
    track((-5.95, -2.25), (-5.9, -0.5))          # corner 53 -> pins 1, 2
    track((-5.95, 7.65), (-5.9, 6.7))            # corner 52 -> pin 11
    for pad_xy, via_xy in [((-3.2, -2.2), (-3.2, -1.0)), ((0.0, -2.2), (0.0, -1.0)),
                           ((3.2, -2.2), (3.2, -1.0)), ((-5.9, -0.5), (-4.6, -0.5)),
                           ((-5.9, 6.7), (-4.6, 6.4)), ((-3.2, 7.6), (-3.2, 6.4))]:
        track(pad_xy, via_xy)
        put_via(m2b(*via_xy))
        n += 1

    # module thermal pad: vias between the paste segments
    epad = [p.GetPosition() for p in u1.Pads() if p.GetNumber() == "49"]
    xs = sorted({q.x for q in epad}); ys = sorted({q.y for q in epad})
    for i in range(len(xs) - 1):
        for j in range(len(ys) - 1):
            put_via(pcbnew.VECTOR2I((xs[i] + xs[i + 1]) // 2, (ys[j] + ys[j + 1]) // 2))
            n += 1
    if failed:
        print("no room for a GND via at:", ", ".join(failed), "(pour must connect these)")
    return n


def add_gnd_zones(board, gnd):
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        z = pcbnew.ZONE(board)
        z.SetLayer(layer)
        z.SetNet(gnd)
        z.SetZoneName("GND " + board.GetLayerName(layer))
        z.SetLocalClearance(mm(0.25))
        z.SetMinThickness(mm(0.2))
        z.SetPadConnection(pcbnew.ZONE_CONNECTION_THT_THERMAL)  # solid for SMD, thermal for J1 (hand soldering)
        z.SetThermalReliefGap(mm(0.25))
        z.SetThermalReliefSpokeWidth(mm(0.3))
        z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
        o = z.Outline()
        o.NewOutline()
        for x, y in [(ANT_X, Y0), (X0 + W, Y0), (X0 + W, Y0 + H), (ANT_X, Y0 + H)]:
            o.Append(mm(x), mm(y))
        board.Add(z)


def apply_netclasses(board):
    """KiCad 7 doesn't apply project netclass patterns to a board loaded from
    Python, so set them on the nets directly (the router reads these)."""
    ds = board.GetDesignSettings()
    ds.m_CopperEdgeClearance = mm(0.3)
    ds.m_MinClearance = mm(0.15)
    ds.m_TrackMinWidth = mm(0.15)
    ds.m_ViasMinSize = mm(0.6)
    ds.m_MinThroughDrill = mm(0.3)
    ns = ds.m_NetSettings
    d = ns.m_DefaultNetClass
    d.SetClearance(mm(0.15)); d.SetTrackWidth(mm(0.2))
    d.SetViaDiameter(mm(0.6)); d.SetViaDrill(mm(0.3))
    pwr = pcbnew.NETCLASS("Power")
    pwr.SetClearance(mm(0.2)); pwr.SetTrackWidth(mm(0.3))
    pwr.SetViaDiameter(mm(0.6)); pwr.SetViaDrill(mm(0.3))
    ns.m_NetClasses["Power"] = pwr
    for name, net in board.GetNetsByName().items():
        if str(name) in POWER_NETS:
            net.SetNetClass(pwr)


def write_project():
    pro = {
        "board": {"design_settings": {
            "defaults": {"board_outline_line_width": 0.1, "copper_line_width": 0.2,
                         "silk_line_width": 0.12, "silk_text_size_h": 0.8,
                         "silk_text_size_v": 0.8, "silk_text_thickness": 0.12},
            "rules": {"min_clearance": 0.15, "min_track_width": 0.15,
                      "min_via_diameter": 0.6, "min_via_annular_width": 0.15,
                      "min_through_hole_diameter": 0.3, "min_hole_clearance": 0.25,
                      "min_hole_to_hole": 0.5, "min_copper_edge_clearance": 0.3,
                      "min_silk_clearance": 0.0, "min_text_height": 0.6,
                      "min_text_thickness": 0.1},
            "track_widths": [0.0, 0.2, 0.3, 0.5],
            "via_dimensions": [{"diameter": 0.0, "drill": 0.0}, {"diameter": 0.6, "drill": 0.3}],
        }},
        "libraries": {"pinned_footprint_libs": [], "pinned_symbol_libs": []},
        "meta": {"filename": PROJECT + ".kicad_pro", "version": 1},
        "net_settings": {
            "classes": [
                {"name": "Default", "clearance": 0.15, "track_width": 0.2,
                 "via_diameter": 0.6, "via_drill": 0.3, "microvia_diameter": 0.3,
                 "microvia_drill": 0.1, "diff_pair_width": 0.2, "diff_pair_gap": 0.25,
                 "diff_pair_via_gap": 0.25, "bus_width": 12, "wire_width": 6,
                 "line_style": 0, "pcb_color": "rgba(0, 0, 0, 0.000)",
                 "schematic_color": "rgba(0, 0, 0, 0.000)"},
                {"name": "Power", "clearance": 0.2, "track_width": 0.3,
                 "via_diameter": 0.6, "via_drill": 0.3, "microvia_diameter": 0.3,
                 "microvia_drill": 0.1, "diff_pair_width": 0.2, "diff_pair_gap": 0.25,
                 "diff_pair_via_gap": 0.25, "bus_width": 12, "wire_width": 6,
                 "line_style": 0, "pcb_color": "rgba(0, 0, 0, 0.000)",
                 "schematic_color": "rgba(0, 0, 0, 0.000)"},
            ],
            "meta": {"version": 3},
            "net_colors": None,
            "netclass_assignments": None,
            "netclass_patterns": [{"netclass": "Power", "pattern": n} for n in POWER_NETS],
        },
        "pcbnew": {"page_layout_descr_file": ""},
        "sheets": [],
        "text_variables": {},
    }
    with open(os.path.join(ROOT, PROJECT + ".kicad_pro"), "w") as f:
        json.dump(pro, f, indent=2)
    with open(os.path.join(ROOT, "fp-lib-table"), "w") as f:
        f.write('(fp_lib_table\n  (lib (name "Espressif")(type "KiCad")(uri "${KIPRJMOD}/lib/Espressif.pretty")'
                '(options "")(descr "Espressif official footprints"))\n)\n')
    with open(os.path.join(ROOT, "sym-lib-table"), "w") as f:
        f.write('(sym_lib_table\n  (lib (name "DaiBee")(type "KiCad")(uri "${KIPRJMOD}/lib/DaiBee.kicad_sym")'
                '(options "")(descr "DaiBee custom symbols"))\n)\n')


def build():
    board = pcbnew.BOARD()
    ds = board.GetDesignSettings()
    ds.SetCopperLayerCount(2)
    board.SetCopperLayerCount(2)
    ds.SetBoardThickness(mm(1.6))
    add_outline(board)
    # Drill/place origin at the lower-left corner: production files get
    # positive coordinates (fab.py uses it for Gerbers, drill and CPL).
    ds.SetAuxOrigin(pt(X0, Y0 + H))
    ds.SetGridOrigin(pt(X0, Y0 + H))

    nets = {}
    for name in sorted(design.NETS):
        ni = pcbnew.NETINFO_ITEM(board, name)
        board.Add(ni)
        nets[name] = ni

    for p in design.PARTS:
        ref = p["ref"]
        if ref not in PLACE:
            raise KeyError(f"no placement for {ref}")
        lib, name = p["footprint"].split(":")
        fp = pcbnew.FootprintLoad(fp_lib_path(lib), name)
        if fp is None:
            raise RuntimeError(f"footprint {p['footprint']} not found")
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        fp.SetReference(ref)
        fp.SetValue(p["value"])
        if p["lcsc"]:
            fp.SetProperty("LCSC", p["lcsc"])
        if p["mpn"]:
            fp.SetProperty("MPN", p["mpn"])
        attrs = fp.GetAttributes()
        if p["dnp"] or not p["lcsc"]:
            attrs |= pcbnew.FP_EXCLUDE_FROM_BOM | pcbnew.FP_EXCLUDE_FROM_POS_FILES
        fp.SetAttributes(attrs)
        fp.Value().SetVisible(False)
        # References go to the assembly drawing (F.Fab), not the silkscreen.
        fp.Reference().SetVisible(False)
        board.Add(fp)
        x, y, rot, side = PLACE[ref]
        fp.SetPosition(pt(x, y))
        if side == "B":
            fp.Flip(pt(x, y), False)
        fp.SetOrientationDegrees(rot)
        for pad in fp.Pads():
            num = pad.GetNumber()
            if num == "":
                continue
            net = p["pins"].get(num)
            if net:
                pad.SetNet(nets[net])
    add_keepout(board)
    add_edge_ring(board)
    nf = add_gnd_fanout(board)
    add_labels(board)
    write_project()
    board.Save(PCB)
    print("placed", len(design.PARTS), "parts,", nf, "GND vias ->", PCB)


if __name__ == "__main__":
    build()
