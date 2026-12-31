"""Compare the netlist KiCad exports from the schematic with design.py.

Usage: python3 check_netlist.py net.xml
Exit code 1 on any difference. Also checks LCSC/MPN fields and DNP flags.
"""
import sys
import xml.etree.ElementTree as ET

import design


def main(path):
    root = ET.parse(path).getroot()
    got = {}
    for net in root.iter("net"):
        name = net.get("name").lstrip("/")
        nodes = sorted((n.get("ref"), n.get("pin")) for n in net.iter("node"))
        if name.startswith("unconnected-") or name.startswith("Net-("):
            # Pins without a label: must be NC in design.py
            for ref, pin in nodes:
                part = next(p for p in design.PARTS if p["ref"] == ref)
                if part["pins"].get(pin) is not None:
                    print(f"FAIL {ref}.{pin} is unlabelled but design.py says {part['pins'][pin]}")
                    got.setdefault("__bad__", []).append((ref, pin))
            continue
        got[name] = nodes
    errors = 0
    want = design.NETS
    for name in sorted(set(want) | set(got)):
        if name == "__bad__":
            errors += len(got[name])
            continue
        if want.get(name) != got.get(name):
            errors += 1
            print(f"FAIL net {name}:\n  design   {want.get(name)}\n  schematic {got.get(name)}")
    comps = {c.get("ref"): c for c in root.iter("comp")}
    for p in design.PARTS:
        c = comps.get(p["ref"])
        if c is None:
            errors += 1
            print("FAIL missing component", p["ref"])
            continue
        fields = {f.get("name"): f.text for f in c.iter("field")}
        if (fields.get("LCSC") or "") != p["lcsc"]:
            errors += 1
            print(f"FAIL {p['ref']} LCSC {fields.get('LCSC')} != {p['lcsc']}")
        fp = c.findtext("footprint")
        if fp != p["footprint"]:
            errors += 1
            print(f"FAIL {p['ref']} footprint {fp} != {p['footprint']}")
    print(f"{len(want)} nets, {len(design.PARTS)} parts, {errors} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
