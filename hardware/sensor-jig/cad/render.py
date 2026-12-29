"""Blender render of the sensor jig (run by render.sh; needs out/ from jig.py).

blender -b -P render.py -- <view> <out.png> <labels.json>
views: assembly, exploded, closeup
"""
import json
import math
import os
import sys

import bpy
from bpy_extras.object_utils import world_to_camera_view
from mathutils import Vector

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
view, png, labels_path = sys.argv[sys.argv.index("--") + 1:][:3]

LABELS = {
    "assembly": {
        "buy_solenoid_tsn0101b": "solenoid TSN0101B (12 V, 1.2 A)", "made_cradle": "solenoid cradle + strap",
        "made_knob_R": "knob (M6 lead screw)", "made_knob_L": "knob", "made_fan1_L": "fan jaw (whiffletree)",
        "made_pad_bo_R": "TPU pads (4 per side)", "buy_mouse_placeholder": "mouse (dummy 62 x 118 on skates)",
        "made_track_body": "track: lands + skate wings", "made_base": "base plate 304 x 194",
        "buy_rods_d6_L": "2x d6 guide rods", "made_carriage_R": "clamp carriage",
        "buy_probe_clip": "probe clip: sensor pin 9 MOTION / pin 3 GND",
    },
    "exploded": {
        "made_base": "base (M3/M2 heat-set inserts)", "buy_mgn7h_rail": "MGN7 rail 105",
        "buy_mgn7h_carriage": "MGN7H carriage", "made_slide_bar": "slide bar", "buy_surface": "tracking surface (white)",
        "made_track_body": "track body", "buy_solenoid_tsn0101b": "solenoid", "made_strap": "strap",
        "made_carriage_R": "carriage (M6 nut inside)", "made_fan1_R": "fan 1", "made_fan2_b_R": "fan 2",
        "made_pad_bo_R": "pad (TPU)", "made_knob_R": "knob", "buy_mouse_placeholder": "mouse",
    },
    "closeup": {
        "buy_solenoid_tsn0101b": "solenoid (in a 2 mm base pocket)", "buy_plunger": "push pin, clamped in the bar (M3 set screw)",
        "made_cradle": "cradle + shim: holds the solenoid both ways", "made_slide_bar": "slide bar on MGN7H",
        "buy_surface": "surface 0.5 below the rest plane", "buy_mouse_placeholder": "mouse on skates, sensor at Y 0",
        "buy_stop_screw_m4": "end stop: M4 screw (2.0 mm)", "made_track_body": "home stop: bridge under the bar",
        "buy_mgn7h_rail": "MGN7 rail", "made_strap": "strap + foam (0.3 squeeze)",
    },
}
LABEL_AT = {"assembly": {"made_base": (120, -70, 0), "made_knob_L": (-165, 0, 13), "made_track_body": (-17, -60, 12),
                         "buy_solenoid_tsn0101b": (0, 85, 17), "made_cradle": (-16, 100, 10)},
            "closeup": {"made_track_body": (0, -56, 4), "buy_stop_screw_m4": (0, -78, 4.5), "buy_plunger": (0, 63, 6),
                        "made_cradle": (0, 101, 10), "buy_surface": (0, 30, 11.3), "made_slide_bar": (0, -20, 9.5),
                        "buy_mgn7h_rail": (0, 40, 2.5), "buy_solenoid_tsn0101b": (0, 82, 13)}}

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
meta = json.load(open(os.path.join(OUT, "parts", "render.json")))


def import_stl(path):
    if hasattr(bpy.ops.wm, "stl_import"):
        try:
            bpy.ops.wm.stl_import(filepath=path)
            return bpy.context.selected_objects[0]
        except Exception:
            pass
    bpy.ops.import_mesh.stl(filepath=path)
    return bpy.context.selected_objects[0]


def material(name, rgb, rough=0.5, metal=0.0, alpha=1.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*rgb, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    if alpha < 1.0:
        b.inputs["Alpha"].default_value = alpha
        m.blend_method = "BLEND"
    return m


objs = {}
src = os.path.join(OUT, "section" if view == "closeup" else "parts")
for fn in sorted(os.listdir(src)):
    if not fn.endswith(".stl"):
        continue
    n = fn[:-4]
    info = meta[n]
    if view == "exploded" and n == "buy_probe_clip":
        continue
    o = import_stl(os.path.join(src, fn))
    o.name = n
    metal = 0.7 if info["color"] in ([0.72, 0.74, 0.78], [0.55, 0.57, 0.6], [0.82, 0.83, 0.86]) else 0.0
    alpha = 0.45 if (n == "buy_mouse_placeholder" and view != "exploded") else 1.0
    o.data.materials.append(material(n, info["color"], 0.35 if metal else 0.55, metal, alpha))
    if view == "exploded":
        o.location.z += info["explode_dz"] * 1.6
        if n[-2:] in ("_R", "_L"):
            sx = 1 if n.endswith("_R") else -1
            fixed = any(k in n for k in ("end_block", "post_", "rods", "lead_screw", "nut_jam", "nut_knob", "washer"))
            o.location.x += sx * (120 if "knob" in n else (95 if fixed else 55))
    objs[n] = o

cam_data = bpy.data.cameras.new("cam")
cam = bpy.data.objects.new("cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
if view == "assembly":
    target, dist, el, az, lens = Vector((0, 12, 8)), 760, 38, -62, 50
elif view == "exploded":
    target, dist, el, az, lens = Vector((0, 12, 70)), 980, 22, -58, 50
else:
    target, dist, el, az, lens = Vector((0, 12, 12)), 330, 12, 8, 50
cam_data.lens = lens
cam_data.clip_start = 1
cam_data.clip_end = 5000
e, a = math.radians(el), math.radians(az)
cam.location = target + Vector((dist * math.cos(e) * math.cos(a), dist * math.cos(e) * math.sin(a), dist * math.sin(e)))
cam.rotation_euler = (target - cam.location).to_track_quat("-Z", "Y").to_euler()

world = bpy.data.worlds.new("w")
scene.world = world
world.use_nodes = True
world.node_tree.nodes["Background"].inputs[0].default_value = (0.92, 0.93, 0.95, 1)
world.node_tree.nodes["Background"].inputs[1].default_value = 0.7
for loc, energy in (((300, -500, 700), 3.0), ((-500, 200, 300), 1.2), ((500, 300, 200), 0.8)):
    ld = bpy.data.lights.new("sun", "SUN")
    ld.energy = energy
    lo = bpy.data.objects.new("sun", ld)
    lo.location = loc
    lo.rotation_euler = (Vector((0, 0, 0)) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    scene.collection.objects.link(lo)

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = 64
scene.cycles.use_denoising = False
scene.cycles.max_bounces = 4
scene.render.resolution_x = 1600
scene.render.resolution_y = 1000
scene.render.film_transparent = False
scene.view_settings.view_transform = "Standard"
scene.render.filepath = png
bpy.ops.render.render(write_still=True)

anchors = {}
W, H = scene.render.resolution_x, scene.render.resolution_y
for n, text in LABELS[view].items():
    o = objs.get(n)
    if not o:
        continue
    bb = [o.matrix_world @ Vector(c) for c in o.bound_box]
    c = sum(bb, Vector()) / 8
    if n in LABEL_AT.get(view, {}):
        c = Vector(LABEL_AT[view][n])
    p = world_to_camera_view(scene, cam, c)
    anchors[n] = {"text": text, "x": p.x * W, "y": (1 - p.y) * H}
json.dump(anchors, open(labels_path, "w"), indent=1)
