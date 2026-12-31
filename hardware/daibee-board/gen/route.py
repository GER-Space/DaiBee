"""Autoroute the placed board with Freerouting, then pour GND and run DRC.

KiCad 7 can only import a Specctra session in the GUI, so the .ses file is
parsed here and the tracks and vias are added through the pcbnew API.
"""
import os
import re
import subprocess
import sys

import pcbnew

import gen_pcb

FREEROUTING = os.environ.get("FREEROUTING_JAR", "/tmp/fr/fr.jar")
WORK = "/tmp/daibee-route"


def tokenize(s):
    return re.findall(r'\(|\)|"[^"]*"|[^\s()]+', s)


def parse(tokens):
    stack, cur = [], []
    for t in tokens:
        if t == "(":
            stack.append(cur)
            cur = []
        elif t == ")":
            done = cur
            cur = stack.pop()
            cur.append(done)
        else:
            cur.append(t.strip('"'))
    return cur[0]


def find(node, key):
    for c in node:
        if isinstance(c, list) and c and c[0] == key:
            yield c


def load_session(path):
    tree = parse(tokenize(open(path).read()))
    routes = next(find(tree, "routes"))
    res = next(find(routes, "resolution"))
    scale = {"um": 1e-3, "mm": 1.0, "mil": 0.0254}[res[1]] / float(res[2])  # -> mm
    vias_pad = {}
    for lib in find(routes, "library_out"):
        for ps in find(lib, "padstack"):
            shapes = [c for sh in find(ps, "shape") for c in sh if isinstance(c, list)]
            dia = float(shapes[0][2]) * scale if shapes else 0.6
            vias_pad[ps[1]] = dia
    wires, vias = [], []
    for nw in find(routes, "network_out"):
        for net in find(nw, "net"):
            name = net[1]
            for w in find(net, "wire"):
                for path in find(w, "path"):
                    layer, width = path[1], float(path[2]) * scale
                    coords = [float(v) * scale for v in path[3:] if not isinstance(v, list)]
                    pts = [(coords[i], -coords[i + 1]) for i in range(0, len(coords) - 1, 2)]
                    wires.append((name, layer, width, pts))
            for v in find(net, "via"):
                vias.append((name, v[1], float(v[2]) * scale, -float(v[3]) * scale))
    return wires, vias, vias_pad


def patch_dsn_classes(path):
    """Put the power nets into the Power class of the DSN file.

    KiCad 7 exports the Power class (width/clearance) but assigns nets through
    the project's pattern rules, which aren't active when the board is loaded
    from Python, so every net ends up in kicad_default."""
    text = open(path).read()
    m = re.search(r'\(class kicad_default ""(.*?)\(circuit', text, re.S)
    if not m:
        raise RuntimeError("no kicad_default class in DSN")
    nets = m.group(1).split()
    power = [n for n in nets if n in gen_pcb.POWER_NETS]
    rest = [n for n in nets if n not in gen_pcb.POWER_NETS]
    text = text[:m.start(1)] + " " + " ".join(rest) + "\n      " + text[m.end(1):]
    text, count = re.subn(r"\(class Power\s*\n", "(class Power " + " ".join(power) + "\n", text)
    if count != 1:
        raise RuntimeError("no Power class in DSN")
    # GND is handled by the pours and the fan-out vias: hide it from the router
    # (its pads stay obstacles).
    text, count = re.subn(r"\n\s*\(net GND\s*\n\s*\(pins[^)]*\)\s*\)", "", text)
    if count != 1:
        raise RuntimeError("GND net not found in DSN network")
    text = re.sub(r'(\(class kicad_default ""[^(]*?)\bGND\b', r"\1", text)
    open(path, "w").write(text)
    return power


def autoroute(board, passes=60):
    os.makedirs(WORK, exist_ok=True)
    dsn = os.path.join(WORK, "board.dsn")
    ses = os.path.join(WORK, "board.ses")
    if os.path.exists(ses):
        os.remove(ses)
    if not pcbnew.ExportSpecctraDSN(board, dsn):
        raise RuntimeError("DSN export failed")
    patch_dsn_classes(dsn)
    cmd = ["java", "-jar", FREEROUTING, "-de", dsn, "-do", ses, "-mp", str(passes),
           "--gui.enabled=false", "--feature_flags.save_jobs=false",
           "--usage_and_diagnostic_data.disable_analytics=true"]
    log = open(os.path.join(WORK, "freerouting.log"), "w")
    subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=1800)
    if not os.path.exists(ses):
        raise RuntimeError("Freerouting produced no session, see " + log.name)
    return ses


def apply_session(board, ses):
    wires, vias, pads = load_session(ses)
    layers = {"F.Cu": pcbnew.F_Cu, "B.Cu": pcbnew.B_Cu}
    nets = board.GetNetsByName()
    for name, layer, width, pts in wires:
        net = nets[name]
        for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
            t = pcbnew.PCB_TRACK(board)
            t.SetStart(gen_pcb.pt(x1, y1)); t.SetEnd(gen_pcb.pt(x2, y2))
            t.SetWidth(gen_pcb.mm(width)); t.SetLayer(layers[layer]); t.SetNet(net)
            board.Add(t)
    for name, ps, x, y in vias:
        v = pcbnew.PCB_VIA(board)
        v.SetPosition(gen_pcb.pt(x, y))
        v.SetWidth(gen_pcb.mm(pads.get(ps, 0.6)))
        v.SetDrill(gen_pcb.mm(0.3))
        v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
        v.SetNet(nets[name])
        board.Add(v)
    return len(wires), len(vias)


def cleanup(board):
    """Remove zero-length and duplicate segments, then dangling stubs that
    Freerouting sometimes leaves behind. Returns the number removed."""
    removed = 0
    seen = set()
    for t in list(board.GetTracks()):
        if t.Type() != pcbnew.PCB_TRACE_T:
            continue
        a, b = (t.GetStart().x, t.GetStart().y), (t.GetEnd().x, t.GetEnd().y)
        key = (t.GetLayer(), t.GetNetCode(), min(a, b), max(a, b))
        if a == b or key in seen:
            board.Remove(t)
            removed += 1
        else:
            seen.add(key)
    while True:
        board.BuildConnectivity()
        conn = board.GetConnectivity()
        dangling = [t for t in board.GetTracks()
                    if t.Type() == pcbnew.PCB_TRACE_T and conn.TestTrackEndpointDangling(t, False)]
        if not dangling:
            break
        for t in dangling:
            board.Remove(t)
            removed += 1
    return removed


def stitch_gnd(board, pitch=2.5, margin=0.7):
    """Add GND vias on a grid wherever both GND pours are present with
    `margin` mm to their edges (so no other copper is near) and no footprint
    courtyard is in the way. Ties the top pour islands to the bottom plane."""
    zones = {z.GetLayer(): z for z in board.Zones()
             if not z.GetIsRuleArea() and z.GetNetname() == "GND"}
    safe = {}
    for layer, z in zones.items():
        poly = z.GetFilledPolysList(layer).CloneDropTriangulation()
        poly.Deflate(gen_pcb.mm(margin), 16)
        safe[layer] = poly
    blocked = []
    for fp in board.GetFootprints():
        for side in (pcbnew.F_CrtYd, pcbnew.B_CrtYd):
            c = fp.GetCourtyard(side)
            if c.OutlineCount():
                bb = c.BBox()
                bb.Inflate(gen_pcb.mm(0.3))
                blocked.append(bb)
    gnd = board.GetNetsByName()["GND"]
    added = 0
    y = gen_pcb.Y0 + 1.25
    while y < gen_pcb.Y0 + gen_pcb.H - 1.0:
        x = gen_pcb.ANT_X + 1.25
        while x < gen_pcb.X0 + gen_pcb.W - 1.0:
            p = gen_pcb.pt(x, y)
            if (all(safe[l].Contains(p) for l in (pcbnew.F_Cu, pcbnew.B_Cu))
                    and not any(bb.Contains(p) for bb in blocked)):
                v = pcbnew.PCB_VIA(board)
                v.SetPosition(p)
                v.SetWidth(gen_pcb.mm(0.6))
                v.SetDrill(gen_pcb.mm(0.3))
                v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
                v.SetNet(gnd)
                board.Add(v)
                added += 1
            x += pitch
        y += pitch
    # Second pass: every top-pour island that has GND pads but no via yet gets
    # one, at the point nearest its centre with enough clearance. Passives may
    # sit above it (vias are tented); not the module, button, USB-C or inductor.
    no_go = {"U1", "SW1", "J2", "L1", "J1"}
    big = []
    for fp in board.GetFootprints():
        if fp.GetReference() in no_go:
            bb = fp.GetCourtyard(pcbnew.F_CrtYd).BBox()
            bb.Inflate(gen_pcb.mm(0.3))
            big.append(bb)
    top = zones[pcbnew.F_Cu].GetFilledPolysList(pcbnew.F_Cu)
    tight = {}
    for layer, z in zones.items():
        poly = z.GetFilledPolysList(layer).CloneDropTriangulation()
        poly.Deflate(gen_pcb.mm(0.55), 16)
        tight[layer] = poly
    vias = [t.GetPosition() for t in board.GetTracks() if t.Type() == pcbnew.PCB_VIA_T]
    pads = [p.GetPosition() for p in board.GetPads() if p.GetNetname() == "GND"]
    for i in range(top.OutlineCount()):
        if any(top.Contains(v, i) for v in vias) or not any(top.Contains(p, i) for p in pads):
            continue
        bb = top.Outline(i).BBox()
        cx, cy = bb.Centre().x, bb.Centre().y
        best = None
        step = gen_pcb.mm(0.25)
        for yy in range(bb.GetY(), bb.GetBottom(), step):
            for xx in range(bb.GetX(), bb.GetRight(), step):
                p = pcbnew.VECTOR2I(xx, yy)
                if (top.Contains(p, i) and all(tight[l].Contains(p) for l in tight)
                        and not any(b.Contains(p) for b in big)):
                    d = (xx - cx) ** 2 + (yy - cy) ** 2
                    if best is None or d < best[0]:
                        best = (d, p)
        if best:
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(best[1])
            v.SetWidth(gen_pcb.mm(0.6))
            v.SetDrill(gen_pcb.mm(0.3))
            v.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
            v.SetNet(gnd)
            board.Add(v)
            added += 1
    return added


def main():
    board = pcbnew.LoadBoard(gen_pcb.PCB)
    gen_pcb.apply_netclasses(board)
    if "--reuse" in sys.argv:
        ses = os.path.join(WORK, "board.ses")
    else:
        ses = autoroute(board)
    nw, nv = apply_session(board, ses)
    nc = cleanup(board)
    gen_pcb.add_gnd_zones(board, board.GetNetsByName()["GND"])
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    ns = stitch_gnd(board)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.Save(gen_pcb.PCB)
    unrouted = board.GetConnectivity().GetUnconnectedCount(True)
    print(f"routed: {nw} wire paths, {nv} vias, removed {nc} stray segments, {ns} GND stitching vias, unconnected: {unrouted}")


if __name__ == "__main__":
    main()
