#!/usr/bin/env python3
"""Write the JLCPCB fabrication / assembly package to hardware/kicad/fab/.

  fab/gerbers/            Gerber X2 (Protel extensions) + Excellon drill (PTH / NPTH)
  fab/itlubs-bench-v1.1-gerbers.zip   the above, zipped for upload
  fab/bom-jlcpcb.csv      JLCPCB BOM (Comment, Designator, Footprint, LCSC Part #) - SMT parts
  fab/cpl-jlcpcb.csv      JLCPCB CPL (Designator, Mid X, Mid Y, Layer, Rotation) - SMT parts
  fab/bom-full.csv        every part incl. through-hole (hand-soldered) and DNP
  fab/itlubs-bench-v1.1.pdf   copper / silk / fab layers, one page per layer
  fab/render-top.png, fab/render-bottom.png   kicad-cli 3D renders
  fab/drc.rpt             DRC report

usage: python3 tools/make_fab.py      (from hardware/kicad)
"""
import csv
import os
import re
import shutil
import subprocess
import sys
import zipfile

import pcbnew

HERE = os.path.dirname(os.path.abspath(__file__))
KDIR = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from parts import lcsc_for  # noqa: E402

PCB = os.path.join(KDIR, "itlubs-bench.kicad_pcb")
FAB = os.path.join(KDIR, "fab")
NAME = "itlubs-bench-v1.1"

LAYERS = ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu", "F.Paste", "B.Paste", "F.Silkscreen", "B.Silkscreen",
          "F.Mask", "B.Mask", "Edge.Cuts"]

# Rotation offsets KiCad -> JLCPCB placement (same convention as the kicad-jlcpcb-tools
# rotation table).  Still check every part in JLCPCB's placement preview before paying.
JLC_ROT = [
    (r"^SOT-223", 180), (r"^SOT-23", 180), (r"^LQFP-", 270), (r"^QFN-", 270), (r"^MSOP-", 270),
    (r"^Texas_HTSOP-", 270), (r"^SOP-4_", 270), (r"^CP_Elec_", 180),
]


def run(*cmd):
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main():
    os.makedirs(FAB, exist_ok=True)
    gdir = os.path.join(FAB, "gerbers")
    shutil.rmtree(gdir, ignore_errors=True)
    os.makedirs(gdir)
    run("kicad-cli", "pcb", "export", "gerbers", "-o", gdir + "/", "-l", ",".join(LAYERS),
        "--subtract-soldermask", PCB)
    run("kicad-cli", "pcb", "export", "drill", "-o", gdir + "/", "--format", "excellon",
        "--excellon-separate-th", "--excellon-units", "mm", "--generate-map", "--map-format", "gerberx2", PCB)
    for f in os.listdir(gdir):
        if f.endswith(".gbrjob"):
            os.remove(os.path.join(gdir, f))
    zpath = os.path.join(FAB, NAME + "-gerbers.zip")
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for f in sorted(os.listdir(gdir)):
            z.write(os.path.join(gdir, f), f)

    # ------------------------------------------------------------ BOM / CPL
    board = pcbnew.LoadBoard(PCB)
    edge = board.GetBoardEdgesBoundingBox()
    x0, y1 = pcbnew.ToMM(edge.GetX()), pcbnew.ToMM(edge.GetBottom())
    groups = {}
    full = []
    cpl = []
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        val = fp.GetValue()
        fpname = fp.GetFPIDAsString().split(":")[-1]
        part = lcsc_for(ref, val, fp.GetFPIDAsString())
        dnp = fp.IsDNP()
        if part.get("nopart"):
            continue
        full.append(dict(ref=ref, value=val, footprint=fpname, mpn=part["mpn"], mfr=part.get("mfr", ""),
                         note=part.get("note", ""), lcsc=part["lcsc"],
                         assembly="DNP" if dnp else ("JLCPCB SMT" if part["smt"] else "hand-solder (THT)")))
        if dnp or not part["smt"]:
            continue
        # one BOM line per LCSC part (JLC loads one feeder per line): J4 "USB-C CONTROL" and
        # J19 "USB-C REFERENCE" are the same connector
        key = (fpname, part["lcsc"])
        groups.setdefault(key, []).append((ref, val))
        pos = fp.GetPosition()
        rot = fp.GetOrientationDegrees()
        for pat, off in JLC_ROT:
            if re.match(pat, fpname):
                rot += off
                break
        cpl.append((ref, round(pcbnew.ToMM(pos.x) - x0, 4), round(y1 - pcbnew.ToMM(pos.y), 4),
                    "Top" if fp.GetLayer() == pcbnew.F_Cu else "Bottom", round(rot % 360, 1)))

    def natkey(r):
        m = re.match(r"([A-Z]+)(\d+)", r)
        return (m.group(1), int(m.group(2))) if m else (r, 0)

    with open(os.path.join(FAB, "bom-jlcpcb.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Comment", "Designator", "Footprint", "LCSC Part #"])
        for (fpname, lcsc), items in sorted(groups.items(), key=lambda kv: min(natkey(r) for r, _ in kv[1])):
            refs = sorted((r for r, _ in items), key=natkey)
            vals = sorted({v for _, v in items})
            w.writerow([vals[0] if len(vals) == 1 else os.path.commonprefix(vals).strip() or "/".join(vals),
                        ",".join(refs), fpname, lcsc])
    with open(os.path.join(FAB, "cpl-jlcpcb.csv"), "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["Designator", "Mid X", "Mid Y", "Layer", "Rotation"])
        for row in sorted(cpl, key=lambda r: natkey(r[0])):
            w.writerow([row[0], f"{row[1]}mm", f"{row[2]}mm", row[3], row[4]])
    with open(os.path.join(FAB, "bom-full.csv"), "w", newline="") as f:
        w = csv.writer(f)
        # MPN / Manufacturer: the supplier's orderable model and brand for the LCSC part, exactly as
        # LCSC / JLC list it (tools/parts.py); remarks go to Note
        w.writerow(["Designator", "Value", "Footprint", "Manufacturer", "MPN", "LCSC Part #", "Assembly", "Note"])
        for r in sorted(full, key=lambda r: natkey(r["ref"])):
            w.writerow([r["ref"], r["value"], r["footprint"], r["mfr"], r["mpn"], r["lcsc"], r["assembly"], r["note"]])

    # ------------------------------------------------------------ PDF, renders, DRC
    pdf = os.path.join(FAB, NAME + ".pdf")
    if os.path.isdir(pdf):
        shutil.rmtree(pdf)
    # --mode-multipage takes -o as a directory and writes <board>.pdf into it
    run("kicad-cli", "pcb", "export", "pdf", "-o", FAB + os.sep, "--mode-multipage", "--include-border-title",
        "-l", "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Silkscreen,B.Silkscreen,F.Fab,Edge.Cuts",
        "--cl", "Edge.Cuts", PCB)
    os.replace(os.path.join(FAB, os.path.splitext(os.path.basename(PCB))[0] + ".pdf"), pdf)
    for side in ("top", "bottom"):
        run("kicad-cli", "pcb", "render", "-o", os.path.join(FAB, f"render-{side}.png"), "--side", side,
            "-w", "1600", "-h", "1600", "--quality", "high", "--background", "opaque", PCB)
    subprocess.run(["kicad-cli", "pcb", "drc", "--severity-all", "-o", os.path.join(FAB, "drc.rpt"), PCB])
    print("BOM lines:", len(groups), "CPL parts:", len(cpl))


if __name__ == "__main__":
    main()
