"""Write the JLCPCB production files to ../production/.

  daibee-board-gerbers.zip   Gerbers + Excellon drill files (upload as PCB)
  daibee-board-bom.csv       BOM: Comment, Designator, Footprint, LCSC Part #
  daibee-board-cpl.csv       Placement: Designator, Mid X, Mid Y, Layer, Rotation

Rotation and position corrections below were checked against the JLCPCB
placement preview for the first order (2026-12-31). Always check the
placement preview on the JLCPCB order page anyway.
"""
import csv
import math
import os
import re
import shutil
import subprocess
import zipfile

import design

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
PCB = os.path.join(ROOT, "daibee-board.kicad_pcb")
OUT = os.path.join(ROOT, "production")
TMP = "/tmp/daibee-fab"

# (footprint regex, rotation correction in degrees)
# Verified in the JLCPCB preview: pin 1 at the silkscreen marker, leads on pads.
ROTATIONS = [
    (r"^SOT-23$", 180),
    (r"^TSOT-23", 270),
    (r"^USB_C_Receptacle_HRO_TYPE-C-31-M-12", 180),
]

# (footprint regex, (dx, dy) in footprint coordinates, mm)
# JLCPCB places its part origin at the CPL point. Where the KiCad footprint
# origin differs from JLCPCB's part origin, shift the CPL point by this offset
# (rotated with the footprint):
#   - JST EH horizontal: KiCad origin is pin 1, JLCPCB uses the middle pin.
#   - ESP32-C6-MINI-1: Espressif's origin is the module body centre,
#     JLCPCB uses the centre of the pad area (2.7 mm towards the pins).
OFFSETS = [
    (r"^JST_EH_S5B-EH_1x05_P2.50mm_Horizontal$", (5.0, 0.0)),
    (r"^ESP32-C6-MINI-1$", (0.0, 2.7)),
]

LAYERS = "F.Cu,B.Cu,F.Paste,B.Paste,F.Silkscreen,B.Silkscreen,F.Mask,B.Mask,Edge.Cuts"


def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)


def gerbers():
    gdir = os.path.join(TMP, "gerbers")
    shutil.rmtree(gdir, ignore_errors=True)
    os.makedirs(gdir)
    # All files use the board's lower-left corner as origin (drill/place
    # origin), so Gerbers, drill and CPL coordinates are positive and match.
    run("kicad-cli", "pcb", "export", "gerbers", "-o", gdir + "/", "--layers", LAYERS,
        "--subtract-soldermask", "--no-x2", "--use-drill-file-origin", PCB)
    run("kicad-cli", "pcb", "export", "drill", "-o", gdir + "/", "--format", "excellon",
        "--excellon-units", "mm", "--excellon-separate-th", "--drill-origin", "plot", PCB)
    files = sorted(os.listdir(gdir))
    out = os.path.join(OUT, "daibee-board-gerbers.zip")
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for f in files:
            z.write(os.path.join(gdir, f), f)
    return files


def footprint_name(ref):
    p = next(p for p in design.PARTS if p["ref"] == ref)
    return p["footprint"].split(":")[1]


def correction(fp_name):
    for pat, rot in ROTATIONS:
        if re.search(pat, fp_name):
            return rot
    return 0


def offset(fp_name, rot_deg):
    """CPL offset for a footprint, in board coordinates (Y up, as in pos.csv)."""
    for pat, (dx, dy) in OFFSETS:
        if re.search(pat, fp_name):
            # Footprint coordinates are Y-down; KiCad rotation is CCW on screen.
            # In Y-up board coordinates the local Y axis is flipped, then rotated CCW.
            a = math.radians(rot_deg)
            lx, ly = dx, -dy
            return (lx * math.cos(a) - ly * math.sin(a), lx * math.sin(a) + ly * math.cos(a))
    return (0.0, 0.0)


def cpl():
    pos = os.path.join(TMP, "pos.csv")
    run("kicad-cli", "pcb", "export", "pos", "-o", pos, "--format", "csv", "--units", "mm",
        "--side", "both", "--use-drill-file-origin", PCB)
    rows = []
    with open(pos) as f:
        for r in csv.DictReader(f):
            ref = r["Ref"]
            part = next(p for p in design.PARTS if p["ref"] == ref)
            if part["dnp"] or not part["lcsc"]:
                continue
            fp = footprint_name(ref)
            rot = (float(r["Rot"]) + correction(fp)) % 360
            ox, oy = offset(fp, float(r["Rot"]))
            x, y = float(r["PosX"]) + ox, float(r["PosY"]) + oy
            rows.append([ref, f"{x:.3f}mm", f"{y:.3f}mm",
                         "Top" if r["Side"] == "top" else "Bottom", f"{rot:g}"])
    for r in rows:
        x, y = float(r[1][:-2]), float(r[2][:-2])
        if not (0 <= x <= 52 and 0 <= y <= 22):
            raise RuntimeError(f"{r[0]} at {x},{y} is outside the board")
    placed = {r[0] for r in rows}
    want = {p["ref"] for p in design.PARTS if p["lcsc"] and not p["dnp"]}
    if placed != want:
        raise RuntimeError(f"CPL mismatch: missing {want - placed}, extra {placed - want}")
    out = os.path.join(OUT, "daibee-board-cpl.csv")
    with open(out, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
        w.writerows(sorted(rows, key=lambda r: (re.sub(r"\d", "", r[0]), int(re.sub(r"\D", "", r[0])))))
    return len(rows)


def bom():
    groups = {}
    for p in design.PARTS:
        if p["dnp"] or not p["lcsc"]:
            continue
        key = (p["value"], p["footprint"].split(":")[1], p["lcsc"])
        groups.setdefault(key, []).append(p["ref"])
    out = os.path.join(OUT, "daibee-board-bom.csv")
    with open(out, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
        for (value, fp, lcsc), refs in sorted(groups.items(), key=lambda kv: kv[1][0]):
            refs.sort(key=lambda r: (re.sub(r"\d", "", r), int(re.sub(r"\D", "", r))))
            w.writerow([value, ",".join(refs), fp, lcsc])
    return len(groups)


def main():
    os.makedirs(OUT, exist_ok=True)
    os.makedirs(TMP, exist_ok=True)
    files = gerbers()
    n = cpl()
    g = bom()
    print(f"gerbers: {len(files)} files, CPL: {n} parts, BOM: {g} lines -> {OUT}")


if __name__ == "__main__":
    main()
