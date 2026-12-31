#!/usr/bin/env bash
# Rebuild the DaiBee board from gen/design.py:
#   symbols -> schematic -> netlist check -> placement -> autoroute -> DRC
#   -> production files -> docs (schematic PDF, renders, assembly drawing)
#
# Needs KiCad 7 (kicad-cli, pcbnew Python module), kiutils (pip), Java and
# Freerouting 2.x (set FREEROUTING_JAR, default /tmp/fr/fr.jar).
#
#   gen/build.sh            full run, routes the board again
#   gen/build.sh --no-route keep the routed board, only re-check and re-export
set -euo pipefail
cd "$(dirname "$0")"
# KiCad's standard libraries (for the DRC library check)
export KICAD7_FOOTPRINT_DIR="${KICAD7_FOOTPRINT_DIR:-/usr/share/kicad/footprints}"
export KICAD7_SYMBOL_DIR="${KICAD7_SYMBOL_DIR:-/usr/share/kicad/symbols}"
export KICAD7_3DMODEL_DIR="${KICAD7_3DMODEL_DIR:-/usr/share/kicad/3dmodels}"
ROOT=..
DOCS=$ROOT/docs
mkdir -p "$DOCS"

python3 gen_symbols.py
python3 gen_sch.py
kicad-cli sch export netlist -o /tmp/daibee-net.xml --format kicadxml "$ROOT/daibee-board.kicad_sch" >/dev/null
python3 check_netlist.py /tmp/daibee-net.xml

if [[ "${1:-}" != "--no-route" ]]; then
    python3 gen_pcb.py
    python3 route.py
fi
python3 drc.py
python3 fab.py

# Docs
kicad-cli sch export pdf -o "$DOCS/daibee-board-schematic.pdf" "$ROOT/daibee-board.kicad_sch" >/dev/null
kicad-cli pcb export pdf -o "$DOCS/daibee-board-assembly-top.pdf" \
    --layers F.Fab,Edge.Cuts --exclude-value "$ROOT/daibee-board.kicad_pcb" >/dev/null
render() {  # layers, output, extra args
    kicad-cli pcb export svg -o /tmp/daibee-render.svg --layers "$1" --page-size-mode 2 \
        --exclude-drawing-sheet ${3:-} "$ROOT/daibee-board.kicad_pcb" >/dev/null 2>&1
    rsvg-convert -b white -w 1600 /tmp/daibee-render.svg -o "$2"
}
render F.Cu,F.Paste,F.Silkscreen,F.Fab,Edge.Cuts "$DOCS/top.png"
render B.Cu,B.Silkscreen,Edge.Cuts "$DOCS/bottom.png" --mirror
echo "done"
