"""Generate ../daibee-board.kicad_sch from design.py.

Every pin gets a net label at its connection point, so connectivity is exactly
what design.py says. Parts are grouped into blocks with a heading each.
"""
import copy
import os
import uuid

from kiutils.schematic import Schematic
from kiutils.symbol import SymbolLib
from kiutils.items.common import Position, Property, Effects, Font, Justify, PageSettings, TitleBlock
from kiutils.items.schitems import (SchematicSymbol, LocalLabel, NoConnect, Text,
                                    SymbolProjectInstance, SymbolProjectPath,
                                    HierarchicalSheetInstance)

import design

# Deterministic UUIDs (same order of creation -> same IDs), so regenerating
# the schematic only changes what really changed.
_uuid_count = 0


def new_uuid():
    global _uuid_count
    _uuid_count += 1
    return str(uuid.uuid5(uuid.NAMESPACE_URL, f"daibee-board/sch/{_uuid_count}"))

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
PROJECT = "daibee-board"
KICAD_SYMS = "/usr/share/kicad/symbols"

# Block layout: heading, origin (mm), parts in order, spacing (mm).
BLOCKS = [
    ("S21 connector and power select", (25.4, 30.48), ["J1", "JP1", "D1"], 30.48),
    ("USB-C (flashing, logs, bench power)", (25.4, 96.52), ["J2", "R7", "R8", "D2"], 27.94),
    ("Buck 4.5-28 V -> 3.3 V", (152.4, 30.48), ["U2", "C4", "C5", "R9", "C6", "L1", "C7", "C8", "R10", "R11"], 17.78),
    ("ESP32-C6-MINI-1", (165.1, 111.76), ["U1"], 0),
    ("MCU support", (241.3, 96.52), ["C1", "C2", "R1", "C3", "R2", "SW1", "R3", "R4"], 17.78),
    ("S21 RX: unit pin 2 -> IO14 (inverting)", (25.4, 190.5), ["D4", "R12", "D3", "R13", "Q1", "R14"], 22.86),
    ("S21 TX: IO18 -> unit pin 3 (inverting)", (190.5, 190.5), ["Q2", "R15", "R16", "R17", "D5"], 22.86),
    ("LEDs and test pads", (25.4, 254.0), ["R5", "D6", "R6", "D7", "TP1", "TP2", "TP3", "TP4", "TP5"], 20.32),
]

NOTES = [
    ((25.4, 271.78), "Firmware: build with sdkconfig.board-c6 (ESP32-C6, CONFIG_DAIBEE_S21_INVERT=y, RX=IO14, TX=IO18, BOOT=IO9)."),
    ((25.4, 276.86), "JP1: 1-2 (default) powers the board from S21 pin 4 (12-14 V). Cut 1-2 and bridge 2-3 to use pin 1 (5 V)."),
    ((25.4, 281.94), "R17 is not fitted. Fit it only if the unit has no 5 V on S21 pin 1 (pull-up for the TX line)."),
]


def snap(v, g=1.27):
    return round(v / g) * g


def load_symbols():
    libs = {}
    for name in ["Device", "Transistor_FET", "Connector", "Connector_Generic", "Switch", "Jumper"]:
        libs[name] = SymbolLib.from_file(os.path.join(KICAD_SYMS, name + ".kicad_sym"))
    libs["DaiBee"] = SymbolLib.from_file(os.path.join(ROOT, "lib", "DaiBee.kicad_sym"))
    return libs


def find_symbol(libs, lib_id):
    lib, name = lib_id.split(":")
    for s in libs[lib].symbols:
        if s.entryName == name:
            if s.extends:
                raise RuntimeError(f"{lib_id} extends {s.extends}; flattening not implemented")
            s = copy.deepcopy(s)
            s.libraryNickname = lib
            return s
    raise KeyError(lib_id)


def symbol_pins(sym):
    """Connection points of unit 1 (plus common unit 0) in symbol coordinates."""
    out = []
    for u in sym.units:
        if u.unitId in (0, 1):
            out += u.pins
    return out


def label_angle(pin_angle):
    # Pin angle points from the connection point into the body; put the label
    # on the opposite side.
    return {0: 180, 180: 0, 90: 270, 270: 90}[int(pin_angle) % 360]


def make_label(net, x, y, angle):
    just = Justify(horizontally="right") if angle in (180, 270) else Justify(horizontally="left")
    return LocalLabel(text=net, position=Position(X=x, Y=y, angle=angle),
                      effects=Effects(font=Font(width=1.27, height=1.27), justify=just),
                      uuid=new_uuid())


def prop(key, value, x, y, hide=False, pid=None):
    return Property(key=key, value=value, id=pid, position=Position(X=x, Y=y, angle=0),
                    effects=Effects(font=Font(width=1.27, height=1.27), hide=hide))


def bbox_width(sym):
    xs = [float(p.position.X) for p in symbol_pins(sym)] or [0]
    return max(xs) - min(xs)


def main():
    libs = load_symbols()
    parts = {p["ref"]: p for p in design.PARTS}
    sch = Schematic.create_new()
    sch.version = "20230121"
    sch.generator = "eeschema"
    sch.uuid = new_uuid()
    sch.paper = PageSettings(paperSize="A3")
    sch.titleBlock = TitleBlock(title="DaiBee board", date="2026-12-30", revision="1.0",
                                company="GER-Space/DaiBee",
                                comments={1: "Zigbee bridge for Daikin S21, ESP32-C6-MINI-1",
                                          2: "Generated from gen/design.py, edit there and re-run gen/build.sh"})
    sch.sheetInstances = [HierarchicalSheetInstance(instancePath="/", page="1")]

    embedded = {}
    placed = set()
    for title, (ox, oy), refs, spacing in BLOCKS:
        tops = []
        for ref in refs:
            sym = find_symbol(libs, parts[ref]["symbol"])
            tops += [float(pp.position.Y) for pp in symbol_pins(sym)]
        head_y = oy - max(tops + [0]) - 10.16
        sch.texts.append(Text(text=title, position=Position(X=ox, Y=head_y, angle=0),
                              effects=Effects(font=Font(width=2.0, height=2.0, bold=True),
                                              justify=Justify(horizontally="left")),
                              uuid=new_uuid()))
        x = ox
        for ref in refs:
            p = parts[ref]
            sym = find_symbol(libs, p["symbol"])
            if p["symbol"] not in embedded:
                embedded[p["symbol"]] = sym
                sch.libSymbols.append(sym)
            w = bbox_width(sym)
            cx = snap(x + w / 2, 2.54)
            cy = snap(oy, 2.54)
            lib, name = p["symbol"].split(":")
            props = [prop("Reference", ref, cx + 2.54, cy - 6.35, pid=0),
                     prop("Value", p["value"], cx + 2.54, cy + 6.35, pid=1),
                     prop("Footprint", p["footprint"], cx, cy, hide=True, pid=2),
                     prop("Datasheet", "~", cx, cy, hide=True, pid=3)]
            if p["lcsc"]:
                props.append(prop("LCSC", p["lcsc"], cx, cy, hide=True, pid=4))
            if p["mpn"]:
                props.append(prop("MPN", p["mpn"], cx, cy, hide=True, pid=5))
            if p["note"]:
                props.append(prop("Note", p["note"], cx, cy, hide=True, pid=6))
            pins = symbol_pins(sym)
            ss = SchematicSymbol(libraryNickname=lib, entryName=name,
                                 position=Position(X=cx, Y=cy, angle=0), unit=1,
                                 inBom=not p["dnp"], onBoard=True, dnp=p["dnp"],
                                 uuid=new_uuid(), properties=props,
                                 pins={pp.number: new_uuid() for pp in pins})
            ss.instances = [SymbolProjectInstance(name=PROJECT, paths=[
                SymbolProjectPath(sheetInstancePath="/" + sch.uuid, reference=ref, unit=1)])]
            sch.schematicSymbols.append(ss)
            done = set()
            for pp in pins:
                px, py = cx + float(pp.position.X), cy - float(pp.position.Y)
                key = (round(px, 3), round(py, 3))
                if pp.number not in p["pins"]:
                    raise KeyError(f"{ref} pin {pp.number} ({pp.name}) missing in design.py")
                net = p["pins"][pp.number]
                if key in done:
                    continue
                if net is None:
                    if pp.electricalType != "no_connect":
                        sch.noConnects.append(NoConnect(position=Position(X=px, Y=py),
                                                        uuid=new_uuid()))
                    continue
                done.add(key)
                sch.labels.append(make_label(net, px, py, label_angle(float(pp.position.angle or 0))))
            extra = set(p["pins"]) - {pp.number for pp in pins}
            if extra:
                raise KeyError(f"{ref}: design.py pins {extra} not in symbol {p['symbol']}")
            placed.add(ref)
            x += max(spacing, w + 20.32)
    missing = set(parts) - placed
    if missing:
        raise RuntimeError(f"parts not placed in any block: {sorted(missing)}")
    for (x, y), t in NOTES:
        sch.texts.append(Text(text=t, position=Position(X=x, Y=y, angle=0),
                              effects=Effects(font=Font(width=1.5, height=1.5),
                                              justify=Justify(horizontally="left")),
                              uuid=new_uuid()))
    out = os.path.join(ROOT, PROJECT + ".kicad_sch")
    sch.to_file(out)
    print("wrote", out, len(sch.schematicSymbols), "symbols", len(sch.labels), "labels")


if __name__ == "__main__":
    main()
