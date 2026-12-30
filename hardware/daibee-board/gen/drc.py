"""Run DRC on the routed board and print a summary.

Writes docs/drc-report.txt. Silkscreen clipped at the board edge (connector
outlines) is expected and ignored; so are library warnings when the machine
has no global KiCad library table (build.sh sets the library paths).
Exit code 1 on any other violation or unconnected item.
"""
import collections
import os
import re
import sys

import pcbnew

import gen_pcb

IGNORE = {"lib_footprint_issues", "silk_edge_clearance"}


def main(report=os.path.join(gen_pcb.ROOT, "docs", "drc-report.txt")):
    b = pcbnew.LoadBoard(gen_pcb.PCB)
    gen_pcb.apply_netclasses(b)
    pcbnew.WriteDRCReport(b, report, pcbnew.EDA_UNITS_MILLIMETRES, True)
    txt = open(report).read().replace(gen_pcb.ROOT + "/", "")
    open(report, "w").write(txt)
    blocks = [blk for blk in re.split(r"\n(?=\[)", txt) if blk.startswith("[")]
    counts = collections.Counter(re.match(r"\[(\w+)\]", blk).group(1) for blk in blocks)
    unconnected = int(re.search(r"Found (\d+) unconnected", txt).group(1))
    print("DRC:", dict(counts), "unconnected pads:", unconnected)
    bad = 0
    for blk in blocks:
        kind = re.match(r"\[(\w+)\]", blk).group(1)
        if kind in IGNORE:
            continue
        print(blk.strip()[:400])
        bad += 1
    return 1 if bad or unconnected else 0


if __name__ == "__main__":
    sys.exit(main())
