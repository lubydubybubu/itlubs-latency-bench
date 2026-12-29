#!/bin/sh
# Rebuild CAD outputs and render the three views into renders/.
# needs: python3 with cadquery + pillow, blender (4.x, Cycles CPU)
set -e
cd "$(dirname "$0")"
PY=${PYTHON:-python3}
rm -rf out/parts out/section; rm -f out/stl/*.stl out/*.step
$PY jig.py
mkdir -p renders
for v in assembly exploded closeup; do
  blender -b -P render.py -- "$v" "$PWD/renders/$v.png" "$PWD/out/labels_$v.json" > "out/blender_$v.log" 2>&1
done
$PY label.py renders/assembly.png out/labels_assembly.json "Sensor jig - assembly (clamps closed on a 62 mm mouse, slide home)"
$PY label.py renders/exploded.png out/labels_exploded.json "Sensor jig - exploded"
$PY label.py renders/closeup.png out/labels_closeup.json "Section x = 0: slide coupled to the plunger, home and end stops, solenoid" "Z: base top 0 | rail 0-5 | MGN7H top 8 | bar 8-11 | surface 11.5 | rest plane 12 | pin axis 6.0   stroke 2.0, plunger gap 3.0 -> 1.0"
