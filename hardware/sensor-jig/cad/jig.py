#!/usr/bin/env python3
"""Parametric model of the sensor (motion) latency jig (../README.md), CadQuery.

Printed parts are real models (names "made_"); bought parts are simplified dimensioned
placeholders (names "buy_"). The left clamp is the right clamp turned 180 deg about Z, so one
STL serves both sides.

usage:
  python3 jig.py                 # out/: assembly STEP, printable STL, per-part STL for renders
  python3 jig.py --check         # geometry checks only (CI): stops, coupling, fasteners, nut insertion,
                                 # jaw pivot sweep, skate support, overlaps in all poses
"""
import argparse
import functools
import itertools
import json
import math
import os
import sys

import cadquery as cq

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from params import *  # noqa: E402,F403

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "out")
W = cq.Workplane
cache = functools.lru_cache(maxsize=None)


def box(x0, x1, y0, y1, z0, z1):
    return W("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cyl_z(d, z0, z1, x=0.0, y=0.0):
    return W("XY").circle(d / 2).extrude(z1 - z0).translate((x, y, z0))


def cone_z(d0, z0, d1, z1, x=0.0, y=0.0):
    """Frustum from diameter d0 at z0 to d1 at z1 (z1 > z0)."""
    return W("XY").workplane(offset=z0).circle(d0 / 2).workplane(offset=z1 - z0).circle(d1 / 2).loft().translate((x, y, 0))


def cyl_x(d, x0, x1, y=0.0, z=0.0):
    return W("YZ").circle(d / 2).extrude(x1 - x0).translate((x0, y, z))


def cyl_y(d, y0, y1, x=0.0, z=0.0):
    return W("XZ").circle(d / 2).extrude(-(y1 - y0)).translate((x, y0, z))


def hex_x(af, x0, x1, y=0.0, z=0.0):
    """Hex prism along X with its flats vertical (across-flats measured along Y, corners up/down),
    so a nut drops into a slot of width af from above."""
    h = W("YZ").polygon(6, af / math.cos(math.radians(30))).extrude(x1 - x0)
    return h.rotate((0, 0, 0), (1, 0, 0), 30).translate((x0, y, z))


def half_disc(xc, yc, r, z0, z1, x_from=None):
    """Half disc centred on (xc, yc), cut at x = x_from (default xc), extending to +X (away from the mouse)."""
    x_from = xc if x_from is None else x_from
    return cyl_z(2 * r, z0, z1, xc, yc).intersect(box(x_from, xc + r + 1, yc - r - 1, yc + r + 1, z0 - 1, z1 + 1))


def insert_hole(x, y, ztop, d=M3_INSERT_D, depth=M3_INSERT_L):
    return cyl_z(d, ztop - depth, ztop + 1, x, y)


def cbore_hole(x, y, z0, z1, cb_z):
    """M3 clearance through z0..z1, head counterbore from cb_z up."""
    return cyl_z(M3_CLEAR, z0 - 1, z1 + 1, x, y).union(cyl_z(CBORE_D, cb_z, z1 + 1, x, y))


def rotz(sh, ang, cx, cy):
    return sh.rotate((cx, cy, 0), (cx, cy, 1), ang) if ang else sh


def screw_head(x, y, z, head_h=M3_HEAD_H, washer=True):
    """Envelope of an M3 screw head (+ washer) standing on z."""
    s = cyl_z(M3_HEAD_D, z + (M3_WASHER[1] if washer else 0), z + (M3_WASHER[1] if washer else 0) + head_h, x, y)
    return s.union(cyl_z(M3_WASHER[0], z, z + M3_WASHER[1], x, y)) if washer else s


# ------------------------------------------------------------------ base
END_SCREWS_Y = (-42.0, -16.0, 16.0, 42.0)
TRACK_SCREWS = ((-17.5, -40.0), (17.5, -40.0), (-17.5, 40.0), (17.5, 40.0), (-17.5, -75.0), (17.5, -75.0))
CRADLE_SCREWS = ((-20.5, 70.0), (20.5, 70.0), (-20.5, 98.0), (20.5, 98.0))
POST_SCREW_X = (POST_X[0] + POST_X[1]) / 2
SOL_REAR_Y = SOL_FRONT_Y + SOL_BODY[2]
SOL_Z0 = SOL_AXIS_Z - SOL_BODY[1] / 2


def side_xy(x, y, side):
    return (x, y) if side > 0 else (-x, -y)


@cache
def base_plate():
    """One-piece printed base (PETG, 304 x 194 x 6, flat on the bed). M3 inserts for the track,
    end blocks and cradle, M2 inserts for the rail, a 2 mm pocket for the solenoid, clearance
    holes + underside counterbores for the inner posts (screwed from below), feet recesses."""
    b = box(BASE_X[0], BASE_X[1], BASE_Y[0], BASE_Y[1], -BASE_T, 0)
    b = b.edges("|Z").fillet(6.0)
    holes = list(TRACK_SCREWS + CRADLE_SCREWS)
    for side in (1, -1):
        for y in END_SCREWS_Y:
            holes.append(side_xy((END_X[0] + END_X[1]) / 2, y, side))
        for sy in (1, -1):
            x, y = side_xy(POST_SCREW_X, sy * POST_SCREW_Y, side)
            b = b.cut(cyl_z(M3_CLEAR, -BASE_T - 1, 1, x, y)).cut(cyl_z(CBORE_D, -BASE_T - 1, -BASE_T + M3_HEAD_H + 0.2, x, y))
    for x, y in holes:
        b = b.cut(insert_hole(x, y, 0.0))
    for y in RAIL_HOLES_Y:
        b = b.cut(insert_hole(0.0, y, 0.0, M2_INSERT_D, M2_INSERT_L))
    for x, y in FOOT_XY:
        b = b.cut(cyl_z(10.4, -BASE_T - 1, -BASE_T + 1.0, x, y))      # 10 mm bumper recess, 1 deep
    hw = SOL_BODY[0] / 2 + 0.3
    b = b.cut(box(-hw, hw, SOL_FRONT_Y, SOL_REAR_Y + SOL_SHIM, -SOL_POCKET, 1))
    return b


# ------------------------------------------------------------------ center module
@cache
def track_body():
    """Two side lands (mouse rest plane, Z 12) joined by the front wall, widened to +-WING_X in
    front of and behind the clamp carriages (skate supports with level set screws). The wall
    carries the M4 stroke-stop screw; a bridge across the channel is the home stop for the bar's
    front tab. Engraved: sensor line at Y = 0 and 10 mm ticks along the channel (mouse centring)."""
    h = TRACK_W / 2
    c = CHANNEL_W / 2
    t = box(-h, h, TRACK_Y[0], TRACK_Y[1], 0, TRACK_TOP_Z)
    t = t.union(box(-WING_X, WING_X, WING_Y0, TRACK_Y[1], 0, TRACK_TOP_Z))
    t = t.union(box(-WING_X, WING_X, TRACK_Y[0], -WING_Y0, 0, TRACK_TOP_Z))
    t = t.cut(box(-c, c, FRONT_WALL_Y[1], TRACK_Y[1] + 1, -1, TRACK_TOP_Z + 1))
    t = t.union(home_stop())
    # slide-start contact: M3 heat-set insert through the bridge (pressed from the rear)
    t = t.cut(cyl_y(M3_INSERT_D, HOME_STOP_Y[0] - 0.01, HOME_STOP_Y[1] + 0.01, CONTACT_X, CONTACT_Z))
    for x, y in TRACK_SCREWS:
        t = t.cut(cbore_hole(x, y, 0, TRACK_TOP_Z, 4.0))
    for x, y in WING_SCREWS:
        for sx in (1, -1):
            t = t.cut(insert_hole(sx * x, y, TRACK_TOP_Z))
    t = t.cut(cyl_y(5.6, FRONT_WALL_Y[0] - 1, FRONT_WALL_Y[1] + 1, 0, STOP_Z))     # M4 insert hole
    # sensor line and ticks (0.4 deep)
    t = t.cut(box(-WING_X - 1, WING_X + 1, -0.3, 0.3, TRACK_TOP_Z - 0.4, TRACK_TOP_Z + 1))
    for k in range(-6, 7):
        if k == 0:
            continue
        for sx in (-1, 1):
            x0 = sx * c
            t = t.cut(box(min(x0, x0 + sx * 4), max(x0, x0 + sx * 4), 10 * k - 0.25, 10 * k + 0.25, TRACK_TOP_Z - 0.3, TRACK_TOP_Z + 1))
    return t


@cache
def home_stop():
    c = CHANNEL_W / 2
    return box(-c, c, HOME_STOP_Y[0], HOME_STOP_Y[1], 0, HOME_STOP_TOP)


@cache
def slide_bar(dy=0.0):
    """Printed slide bar on the MGN7H carriage (4x M2 countersunk from the top, under the surface
    strip). Front tab: hits the stop screw (end) and the bridge (home). Rear block: blind bore for
    the solenoid push pin + M3 x 3 set screw (insert from the top): pin and bar move as one."""
    hw = BAR_W / 2
    top = CARR[2] + BAR_T
    b = box(-hw, hw, BAR_Y[0], BAR_Y[1], CARR[2], top)
    b = b.union(box(-hw, hw, BAR_Y[0], BAR_Y[0] + TAB_Y, TAB_Z[0], TAB_Z[1]))
    b = b.union(box(-hw, hw, CPL_Y[0], CPL_Y[1], CPL_Z[0], CPL_Z[1]))
    for x, y in CARR_HOLES:
        hz = top - BAR_SCREW_SINK
        b = b.cut(cyl_z(2.4, CARR[2] - 1, top + 1, x, y))
        b = b.cut(cone_z(2.4, hz - (BAR_SCREW[2] + 0.4 - 2.4) / 2, BAR_SCREW[2] + 0.4, hz, x, y))
        b = b.cut(cyl_z(BAR_SCREW[2] + 0.4, hz, top + 1, x, y))
    b = b.cut(cyl_y(PIN_D + 0.1, CPL_Y[0] - 1, CPL_Y[1] + 1, 0, SOL_AXIS_Z))           # pin bore
    b = b.cut(cyl_z(M3_CLEAR, SOL_AXIS_Z, top + 1, 0, CPL_SET_Y))                      # set screw path
    b = b.cut(insert_hole(0, CPL_SET_Y, top, M3_INSERT_D, M3_SHORT_L))
    b = b.cut(contact_foil_box())                                                     # slide-start contact pad pocket
    return b.translate((0, dy, 0))


def contact_foil_box():
    ty = BAR_Y[0] + TAB_Y                                                             # tab rear face (home: bridge face)
    return box(CONTACT_FOIL_X[0], CONTACT_FOIL_X[1], ty - CONTACT_FOIL_T, ty, CONTACT_FOIL_Z[0], CONTACT_FOIL_Z[1])


@cache
def buy_contact_foil(dy=0.0):
    """Slide-start contact, tab side: copper foil pad flush in the tab's rear face (to J21 GND)."""
    return contact_foil_box().translate((0, dy, 0))


@cache
def buy_contact_screw():
    """Slide-start contact, bridge side: M3 x 5 brass pan head from the rear, tip flush with the
    bridge face, lug + washer (CONTACT_SPACER) under the head (to J21 SIG)."""
    d, L, hd, hh = CONTACT_SCREW
    y0 = HOME_STOP_Y[0]
    under = HOME_STOP_Y[1] + CONTACT_SPACER                                           # underside of the head
    s = cyl_y(d, y0, under, CONTACT_X, CONTACT_Z)
    return s.union(cyl_y(hd, under, under + hh, CONTACT_X, CONTACT_Z))


@cache
def buy_bar_screws(dy=0.0):
    """M2 x 5 countersunk (ISO 10642) envelopes: head 0.2 below the bar top, shank into the
    carriage's M2 x 2.5 threads."""
    d, L, hd, hh = BAR_SCREW
    hz = CARR[2] + BAR_T - BAR_SCREW_SINK
    out = None
    for x, y in CARR_HOLES:
        s = cone_z(d, hz - (hd - d) / 2, hd, hz, x, y).union(cyl_z(1.5, hz - L, hz - (hd - d) / 2 + 0.01, x, y))
        out = s if out is None else out.union(s)
    return out.translate((0, dy, 0))


@cache
def buy_surface(dy=0.0):
    hw = BAR_W / 2
    return box(-hw, hw, SURF_Y[0], SURF_Y[1], CARR[2] + BAR_T, CARR[2] + BAR_T + SURF_T).translate((0, dy, 0))


@cache
def buy_rail():
    r = box(-RAIL[0] / 2, RAIL[0] / 2, RAIL_Y[0], RAIL_Y[1], 0, RAIL[1])
    for y in RAIL_HOLES_Y:
        r = r.cut(cyl_z(2.4, -1, RAIL[1] + 1, 0, y)).cut(cyl_z(4.2, RAIL[1] - RAIL_CBORE_DEPTH, RAIL[1] + 1, 0, y))
    return r


@cache
def buy_carriage(dy=0.0):
    """MGN7H block with its 4 M2 threaded holes (12 x 13, 2.5 deep) drawn at the tap drill."""
    w, l, hgt = CARR
    c = box(-w / 2, w / 2, -l / 2, l / 2, 1.5, hgt)
    c = c.cut(box(-RAIL[0] / 2 - 0.1, RAIL[0] / 2 + 0.1, -l, l, 0, RAIL[1] + 0.2))
    for x, y in CARR_HOLES:
        c = c.cut(cyl_z(1.6, hgt - CARR_THREAD[1], hgt + 1, x, y))
    return c.translate((0, dy, 0))


@cache
def buy_stop_screw():
    d, L = STOP_SCREW
    tip = BAR_Y[0] - STROKE
    s = cyl_y(d, tip - L, tip, 0, STOP_Z)
    nut = W("XZ").polygon(6, 7.0 / math.cos(math.radians(30))).extrude(-3.2).translate((0, FRONT_WALL_Y[0] - 3.2, STOP_Z))
    nut = nut.cut(cyl_y(d, FRONT_WALL_Y[0] - 4, FRONT_WALL_Y[0] + 1, 0, STOP_Z))
    return s, nut


# ------------------------------------------------------------------ solenoid + cradle
CRADLE_REAR = (SOL_REAR_Y + SOL_SHIM, SOL_REAR_Y + SOL_SHIM + 4.0)
CRADLE_FRONT = SOL_FRONT_Y - 4.0
CRADLE_INNER = SOL_BODY[0] / 2 + 0.3
CRADLE_OUTER = CRADLE_INNER + CRADLE_WALL
WALL_TOP = SOL_Z0 + SOL_BODY[1] + FOAM_T - FOAM_SQUEEZE


@cache
def cradle():
    """Printed box around the solenoid (which sits in the base pocket). Front wall: holds the
    solenoid forward (return reaction), clearance hole for the pin. Rear wall: takes the pull-in
    reaction through the shim, clearance hole for the rear plunger end. Side walls with M3 inserts
    on top for the strap, 4 mm flanges with 4x M3 to the base."""
    c = box(-CRADLE_OUTER, CRADLE_OUTER, CRADLE_FRONT, CRADLE_REAR[1], 0, WALL_TOP)
    c = c.union(box(-CRADLE_OUTER - 8, CRADLE_OUTER + 8, CRADLE_FRONT + 2, CRADLE_REAR[1], 0, 4.0))
    c = c.cut(box(-CRADLE_INNER, CRADLE_INNER, SOL_FRONT_Y, CRADLE_REAR[0], -1, WALL_TOP + 1))
    c = c.cut(box(-CRADLE_OUTER - 9, CRADLE_OUTER + 9, CRADLE_FRONT - 1, SOL_FRONT_Y, CRADLE_FRONT_TOP, WALL_TOP + 1))
    c = c.cut(cyl_y(PIN_D + 2.0, CRADLE_FRONT - 1, SOL_FRONT_Y + 1, 0, SOL_AXIS_Z))
    c = c.cut(cyl_y(PLUNGER_D + 2.0, CRADLE_REAR[0] - 1, CRADLE_REAR[1] + 1, 0, SOL_AXIS_Z))
    c = c.cut(box(-3.0, 3.0, CRADLE_REAR[0] - 1, CRADLE_REAR[1] + 1, SOL_AXIS_Z, WALL_TOP + 1))   # wire / plunger slot
    for x, y in CRADLE_SCREWS:
        c = c.cut(cyl_z(M3_CLEAR, -1, 5, x, y))
    for sx in (-1, 1):
        c = c.cut(insert_hole(sx * (CRADLE_INNER + CRADLE_WALL / 2), (STRAP_Y[0] + STRAP_Y[1]) / 2, WALL_TOP))
    return c


@cache
def strap():
    s = box(-CRADLE_OUTER, CRADLE_OUTER, STRAP_Y[0], STRAP_Y[1], WALL_TOP, WALL_TOP + STRAP_T)
    for sx in (-1, 1):
        s = s.cut(cyl_z(M3_CLEAR, WALL_TOP - 1, WALL_TOP + STRAP_T + 1, sx * (CRADLE_INNER + CRADLE_WALL / 2), (STRAP_Y[0] + STRAP_Y[1]) / 2))
    return s


@cache
def buy_foam():
    """Foam strip drawn squeezed (FOAM_T - FOAM_SQUEEZE) between the solenoid and the strap."""
    return box(-SOL_BODY[0] / 2, SOL_BODY[0] / 2, STRAP_Y[0], STRAP_Y[1], WALL_TOP - (FOAM_T - FOAM_SQUEEZE), WALL_TOP)


@cache
def buy_shim():
    s = box(-SOL_BODY[0] / 2, SOL_BODY[0] / 2, SOL_REAR_Y, SOL_REAR_Y + SOL_SHIM, SOL_Z0, SOL_Z0 + SOL_BODY[1])
    return s.cut(cyl_y(PLUNGER_D + 2.0, SOL_REAR_Y - 1, SOL_REAR_Y + 1, 0, SOL_AXIS_Z))


@cache
def buy_solenoid():
    w, h, L = SOL_BODY
    z0 = SOL_Z0
    body = box(-w / 2, w / 2, SOL_FRONT_Y, SOL_REAR_Y, z0, z0 + h)
    body = body.cut(box(-w / 2 + 1.2, w / 2 - 1.2, SOL_FRONT_Y + 1.2, SOL_REAR_Y - 1.2, z0 - 1, z0 + h + 1))   # U frame window
    coil = cyl_y(w - 3.0, SOL_FRONT_Y + 1.2, SOL_REAR_Y - 1.2, 0, SOL_AXIS_Z)
    body = body.union(coil.intersect(box(-w, w, SOL_FRONT_Y, SOL_REAR_Y, z0, z0 + h)))
    return body.cut(cyl_y(PLUNGER_D + 0.4, SOL_FRONT_Y - 1, SOL_REAR_Y + 1, 0, SOL_AXIS_Z))     # plunger bore


PIN_TIP_Y = SOL_FRONT_Y - PIN_OUT_HOME
PIN_ENGAGE = CPL_Y[1] - PIN_TIP_Y


@cache
def buy_plunger(dy=0.0):
    """Push pin (front, in the bar's coupling bore) + plunger end (rear), one moving part with the
    bar (the rod inside the coil not drawn)."""
    pin = cyl_y(PIN_D, PIN_TIP_Y, SOL_FRONT_Y, 0, SOL_AXIS_Z)
    rear = cyl_y(PLUNGER_D, SOL_REAR_Y, SOL_REAR_Y + PLUNGER_OUT_HOME, 0, SOL_AXIS_Z)
    return pin.union(rear).translate((0, dy, 0))


# ------------------------------------------------------------------ clamp (right side, +X)
KNOB_X0 = END_X[1] + M6_WASHER[1]
SCREW_END_X = KNOB_X0 + NUT_PAIR + 1.0
JAM_X0 = END_X[0] - M6_WASHER[1] - NUT_PAIR


@cache
def end_block():
    e = box(END_X[0], END_X[1], -END_W / 2, END_W / 2, 0, END_H)
    e = e.edges("|X and >Z").fillet(3.0)
    for sy in (-1, 1):
        e = e.cut(cyl_x(ROD_D, END_X[0] - 1, END_X[1] - 2, sy * ROD_Y, ROD_Z))       # rods pressed in (drawn 6.0)
    e = e.cut(cyl_x(M6_CLEAR, END_X[0] - 1, END_X[1] + 1, 0, SCREW_Z))
    for y in END_SCREWS_Y:
        e = e.cut(cbore_hole((END_X[0] + END_X[1]) / 2, y, 0, END_H, 5.0))
    return e


@cache
def inner_post(sy):
    """Rod post, screwed from below the base (M3 x 6 into an insert in its bottom)."""
    y0, y1 = sorted((sy * (ROD_Y - POST_W / 2), sy * (POST_SCREW_Y + 4.5)))
    p = box(POST_X[0], POST_X[1], y0, y1, 0, POST_TOP)
    p = p.cut(cyl_x(ROD_D, POST_X[0] + 1.5, POST_X[1] + 1, sy * ROD_Y, ROD_Z))
    p = p.cut(cyl_z(M3_INSERT_D, -1, M3_INSERT_L, POST_SCREW_X, sy * POST_SCREW_Y))
    return p


@cache
def buy_rods():
    out = None
    for sy in (-1, 1):
        r = cyl_x(ROD_D, POST_X[0] + 1.5, END_X[1] - 2, sy * ROD_Y, ROD_Z)
        out = r if out is None else out.union(r)
    return out


def buy_lead_screw():
    return cyl_x(ROD_D, SCREW_TIP_X, SCREW_END_X, 0, SCREW_Z)


def nut_x(x0, n=1):
    L = n * M6_NUT_H
    return hex_x(M6_NUT_AF, x0, x0 + L, 0, SCREW_Z).cut(cyl_x(ROD_D, x0 - 1, x0 + L + 1, 0, SCREW_Z))


def washer_x(x0):
    return cyl_x(M6_WASHER[0], x0, x0 + M6_WASHER[1], 0, SCREW_Z).cut(cyl_x(6.4, x0 - 1, x0 + 3, 0, SCREW_Z))


def knob():
    """Printed knob (PLA, white in the photo): fluted grip, hex pocket for two M6 nuts locked
    against each other on the rod (flush with the knob face, they bear on the outer washer)."""
    x0 = KNOB_X0
    k = cyl_x(KNOB[0], x0, x0 + KNOB[1], 0, SCREW_Z)
    for i in range(KNOB_FLUTES):
        a = 2 * math.pi * i / KNOB_FLUTES
        k = k.cut(cyl_x(8.0, x0 + 3, x0 + KNOB[1] + 1, KNOB[0] / 2 * math.cos(a), SCREW_Z + KNOB[0] / 2 * math.sin(a)))
    k = k.cut(cyl_x(M6_CLEAR, x0 - 1, x0 + KNOB[1] - 2, 0, SCREW_Z))
    k = k.cut(hex_x(M6_NUT_AF + 0.2, x0 - 1, x0 + NUT_PAIR + 0.2, 0, SCREW_Z))
    try:
        k = k.faces(">X").edges().fillet(1.5)
    except Exception:
        pass
    return k


def carriage(inner):
    """Clamp carriage: 2 rod bores (6.3), lead screw clearance, M6 nut dropped in from the top
    (flats vertical; fan 1 covers it), M3 insert for the fan 1 pivot, top inner edge stepped back
    (relief for the pad noses)."""
    x1 = inner + CAR_W_X
    c = box(inner, x1, -CAR_Y, CAR_Y, CAR_Z[0], CAR_Z[1])
    c = c.cut(box(inner - 1, inner + CAR_STEP, -CAR_Y - 1, CAR_Y + 1, CAR_STEP_Z, CAR_Z[1] + 1))
    for sy in (-1, 1):
        c = c.cut(cyl_x(ROD_D + FIT_SLIDE, inner - 1, x1 + 1, sy * ROD_Y, ROD_Z))
    c = c.cut(cyl_x(M6_CLEAR + 0.2, inner - 1, x1 + 1, 0, SCREW_Z))
    nx = inner + NUT_FROM_INNER
    af = M6_NUT_AF + 0.2
    c = c.cut(hex_x(af, nx, nx + M6_NUT_H + 0.2, 0, SCREW_Z))
    c = c.cut(box(nx, nx + M6_NUT_H + 0.2, -af / 2, af / 2, SCREW_Z, CAR_Z[1] + 1))       # drop-in slot
    c = c.cut(insert_hole(inner + FAN1_PIVOT_BACK, 0, CAR_Z[1]))
    return c


SLEEVE_HOLE = PIVOT_SLEEVE[0] + PIVOT_SLEEVE[1]
FAN2_CBORE = (M3_WASHER[0] + 0.5, M3_LOWHEAD_H + M3_WASHER[1] + 0.2)


def fan1(inner):
    f = half_disc(inner, 0, FAN1_R, FAN1_Z[0], FAN1_Z[1], inner + FAN1_SETBACK)
    f = f.cut(cyl_z(SLEEVE_HOLE, FAN1_Z[0] - 1, FAN1_Z[1] + 1, inner + FAN1_PIVOT_BACK, 0))
    for sy in (-1, 1):
        f = f.cut(insert_hole(inner + FAN2_PIVOT_BACK, sy * FAN2_Y, FAN1_Z[1]))
    return f


def fan2(inner, sy):
    yc = sy * FAN2_Y
    px = inner + FAN2_PIVOT_BACK
    f = half_disc(inner, yc, FAN2_R, FAN2_Z[0], FAN2_Z[1])
    f = f.cut(cyl_z(SLEEVE_HOLE, FAN2_Z[0] - 1, FAN2_Z[1] + 1, px, yc))
    f = f.cut(cyl_z(FAN2_CBORE[0], FAN2_Z[1] - FAN2_CBORE[1], FAN2_Z[1] + 1, px, yc))     # low head + washer below the pads
    for py in (-1, 1):
        f = f.cut(insert_hole(inner + PAD_PIVOT_BACK, yc + py * PAD_Y, FAN2_Z[1], M3_INSERT_D, 4.5))
    return f


def pad(inner, yc):
    """TPU pad: top half disc on fan 2, bridge, nose hanging NOSE_RELIEF in front of the carriage
    line (clear of the stack when the stages turn), ribbed face at inner - NOSE."""
    p = half_disc(inner, yc, PAD_R, PAD_Z[0], PAD_Z[1])
    p = p.union(box(inner - NOSE, inner, yc - PAD_R, yc + PAD_R, PAD_Z[0], PAD_Z[1]))
    p = p.union(box(inner - NOSE, inner - NOSE_RELIEF, yc - PAD_R, yc + PAD_R, NOSE_BOTTOM_Z, PAD_Z[1]))
    p = p.cut(cyl_z(SLEEVE_HOLE, PAD_Z[0] - 1, PAD_Z[1] + 1, inner + PAD_PIVOT_BACK, yc))
    z = NOSE_BOTTOM_Z + 2.0
    while z < PAD_Z[1] - 2.0:
        p = p.cut(box(inner - NOSE - 1, inner - NOSE + RIB_DEPTH, yc - PAD_R - 1, yc + PAD_R + 1, z, z + RIB_PITCH / 2))
        z += RIB_PITCH
    return p


PAD_TAGS = (("b", 1, "o", 1), ("b", 1, "i", -1), ("f", -1, "i", 1), ("f", -1, "o", -1))   # fan tag, sy, pad tag, py


@cache
def clamp_moving(inner, a1=0.0, a2=(0.0, 0.0), a3=(0.0, 0.0, 0.0, 0.0)):
    """Moving parts of the right clamp for carriage line x = inner. a1: fan 1 angle (deg, CCW
    about +Z), a2: fan 2 b/f angles, a3: pad angles in PAD_TAGS order. Each stage turns about its
    pivot; children follow their parents."""
    p1 = (inner + FAN1_PIVOT_BACK, 0.0)
    P = {"made_carriage": carriage(inner), "made_fan1": rotz(fan1(inner), a1, *p1),
         "buy_pivot_fan1": screw_head(p1[0], p1[1], FAN1_Z[1] + 0.1)}
    for (ftag, sy, ptag, py), ang in zip(PAD_TAGS, a3):
        p2 = (inner + FAN2_PIVOT_BACK, sy * FAN2_Y)
        a2s = a2[0] if sy > 0 else a2[1]
        if f"made_fan2_{ftag}" not in P:
            P[f"made_fan2_{ftag}"] = rotz(rotz(fan2(inner, sy), a2s, *p2), a1, *p1)
            P[f"buy_pivot_fan2_{ftag}"] = rotz(screw_head(p2[0], p2[1], FAN2_Z[1] - FAN2_CBORE[1] + 0.1, M3_LOWHEAD_H), a1, *p1)
        yc = sy * FAN2_Y + py * PAD_Y
        p3 = (inner + PAD_PIVOT_BACK, yc)
        P[f"made_pad_{ftag}{ptag}"] = rotz(rotz(rotz(pad(inner, yc), ang, *p3), a2s, *p2), a1, *p1)
        P[f"buy_pivot_pad_{ftag}{ptag}"] = rotz(rotz(screw_head(p3[0], p3[1], PAD_Z[1]), a2s, *p2), a1, *p1)
    P["buy_nut_carriage"] = nut_x(inner + NUT_FROM_INNER + 0.1)
    return P


@cache
def clamp_fixed():
    return {"made_end_block": end_block(), "made_post_b": inner_post(1), "made_post_f": inner_post(-1),
            "buy_rods_d6": buy_rods(), "buy_lead_screw_m6": buy_lead_screw(),
            "buy_washer_in": washer_x(END_X[0] - M6_WASHER[1]), "buy_nut_jam": nut_x(JAM_X0, 2),
            "buy_washer_out": washer_x(END_X[1]), "made_knob": knob(), "buy_nut_knob": nut_x(KNOB_X0, 2)}


def rot180(sh):
    return sh.rotate((0, 0, 0), (0, 0, 1), 180)


@cache
def clamp_fixed_side(side):
    return {n: (sh if side > 0 else rot180(sh)) for n, sh in clamp_fixed().items()}


@cache
def clamp_moving_side(side, inner, a1=0.0, a2=(0.0, 0.0), a3=(0.0, 0.0, 0.0, 0.0)):
    P = clamp_moving(inner, a1, a2, a3)
    return {n: (sh if side > 0 else rot180(sh)) for n, sh in P.items()}


# ------------------------------------------------------------------ mouse placeholders
@cache
def buy_mouse(name="ref62"):
    """Dummy mouse: shell on 4 corner skates (0.6 mm) standing on the rest plane, lens at Y = 0.
    Width, length, lens offset from the shell centre and plan taper per side from DUMMIES."""
    w, L, off, taper = DUMMIES[name]
    h = MOUSE[2]
    yc = -off
    t = math.tan(math.radians(taper))
    z0 = TRACK_TOP_Z + SKATE_T

    def hw(y):
        return w / 2 + (y - yc) * t

    y0, y1 = yc - L / 2, yc + L / 2
    shell = W("XY").polyline([(-hw(y0), y0), (hw(y0), y0), (hw(y1), y1), (-hw(y1), y1)]).close().extrude(h).translate((0, 0, z0))
    shell = shell.edges("|Z").fillet(14.0)
    shell = shell.faces(">Z").edges().fillet(4.0)
    shell = shell.cut(cyl_z(7.0, z0 - 1, z0 + 2.0, 0, 0))     # lens opening
    skates = None
    for sy in (-1, 1):
        ya, yb = sorted((yc + sy * (L / 2 - 18), yc + sy * (L / 2 - 6)))
        for sx in (-1, 1):
            xo = hw((ya + yb) / 2)
            xa, xb = sorted((sx * (xo - 16), sx * (xo - 6)))
            s = box(xa, xb, ya, yb, TRACK_TOP_Z, z0)
            skates = s if skates is None else skates.union(s)
    return shell, skates


def buy_probe():
    """Mini grabber on sensor pin 9 (MOTION) / pin 3 (GND) - drawn lying above the jaws."""
    z = PAD_Z[1] + M3_WASHER[1] + M3_HEAD_H + 1.0 + 3.5     # the real clip hangs on the sensor pins
    return cyl_x(7.0, 6.0, 46.0, 12.0, z)


# ------------------------------------------------------------------ assembly
COL = {"print_black": (0.12, 0.12, 0.13), "print_dark": (0.22, 0.22, 0.24), "print_white": (0.93, 0.93, 0.9),
       "tpu": (0.05, 0.05, 0.05), "steel": (0.72, 0.74, 0.78), "rail": (0.55, 0.57, 0.6),
       "solenoid": (0.82, 0.83, 0.86), "surface": (0.97, 0.97, 0.97), "mouse": (0.25, 0.3, 0.42),
       "probe": (0.85, 0.08, 0.08), "foam": (0.15, 0.15, 0.15), "skate": (0.9, 0.9, 0.85)}

CLOSED_INNER = MOUSE[0] / 2 + NOSE            # pads on the 62 mm reference dummy
OPEN_INNER = CAR_INNER_MIN + CLAMP_LIMIT       # 58.5: 101 mm dummy
ZERO = (0.0, (0.0, 0.0), (0.0, 0.0, 0.0, 0.0))


def build(inner=CLOSED_INNER, dy=0.0, mouse="ref62", jaw=None):
    """All parts for carriage line `inner` (both sides), slide displacement dy (<= 0), dummy mouse
    name (or None) and jaw angles {side: (a1, a2, a3)} (default straight)."""
    jaw = jaw or {}
    parts = {}

    def add(name, shape, col, kind, dz, stl=None):
        parts[name] = (shape, col, kind, dz, stl)

    add("made_base", base_plate(), "print_black", "printed", -40, "made_base")
    add("made_track_body", track_body(), "print_black", "printed", -10, "made_track_body")
    add("made_slide_bar", slide_bar(dy), "print_dark", "printed", 22, "made_slide_bar")
    add("buy_bar_screws_m2", buy_bar_screws(dy), "steel", "buy", 28)
    add("buy_surface", buy_surface(dy), "surface", "buy", 34)
    add("buy_mgn7h_rail", buy_rail(), "rail", "buy", -22)
    add("buy_mgn7h_carriage", buy_carriage(dy), "rail", "buy", 8)
    s, n = buy_stop_screw()
    add("buy_stop_screw_m4", s, "steel", "buy", 0)
    add("buy_contact_screw_m3_brass", buy_contact_screw(), "steel", "buy", 0)
    add("buy_contact_foil", buy_contact_foil(dy), "steel", "buy", 22)
    add("buy_nut_m4", n, "steel", "buy", 0)
    add("made_cradle", cradle(), "print_black", "printed", 0, "made_cradle")
    add("made_strap", strap(), "print_black", "printed", 60, "made_strap")
    add("buy_foam", buy_foam(), "foam", "buy", 45)
    add("buy_shim", buy_shim(), "steel", "buy", 20)
    add("buy_solenoid_tsn0101b", buy_solenoid(), "solenoid", "buy", 25)
    add("buy_plunger", buy_plunger(dy), "steel", "buy", 25)
    for side, sfx in ((1, "R"), (-1, "L")):
        for n2, sh in clamp_fixed_side(side).items():
            col = {"made_end_block": "print_black", "made_knob": "print_white"}.get(n2, "steel" if n2.startswith("buy") else "print_black")
            stl = n2 if (side > 0 and n2.startswith("made")) else None
            if n2 == "made_post_f":
                stl = None                                    # same STL as made_post_b, mirrored in the slicer
            dz = {"made_knob": 30}.get(n2, 0)
            add(f"{n2}_{sfx}", sh, col, "printed" if n2.startswith("made") else "buy", dz, stl)
        a1, a2, a3 = jaw.get(sfx, ZERO)
        for n2, sh in clamp_moving_side(side, inner, a1, a2, a3).items():
            col = "tpu" if n2.startswith("made_pad") else ("steel" if n2.startswith("buy") else ("print_dark" if "fan" in n2 else "print_black"))
            base_name = n2
            if n2.startswith("made_pad"):
                base_name = "made_pad"
            if n2.startswith("made_fan2"):
                base_name = "made_fan2"
            stl = base_name if side > 0 and n2 in ("made_carriage", "made_fan1", "made_fan2_b", "made_pad_bo") else None
            if side > 0 and stl and (a1 or any(a2) or any(a3)):
                stl = None
            dz = {"made_carriage": 10, "made_fan1": 30}.get(n2, 50 if "fan2" in n2 else (70 if "pad" in n2 else 10))
            add(f"{n2}_{sfx}", sh, col, "printed" if n2.startswith("made") else "buy", dz, stl)
    if mouse:
        shell, skates = buy_mouse(mouse)
        add("buy_mouse_placeholder", shell, "mouse", "buy", 110)
        add("buy_mouse_skates", skates, "skate", "buy", 100)
        add("buy_probe_clip", buy_probe(), "probe", "buy", 130)
    return parts


# print orientation on the H2D bed: rotation about Y (deg) or X, chosen so that guide bores
# print vertical (round) and flat faces lie on the plate
PRINT_ROT = {"made_slide_bar": ("X", 180), "made_pad": ("X", 180), "made_end_block": ("Y", 90),
             "made_post_b": ("Y", -90), "made_carriage": ("Y", 90), "made_knob": ("Y", -90)}


def print_pose(name, sh):
    ax, ang = PRINT_ROT.get(name, ("Z", 0))
    if ang:
        sh = sh.rotate((0, 0, 0), {"X": (1, 0, 0), "Y": (0, 1, 0)}[ax], ang)
    b = sh.val().BoundingBox()
    return sh.translate((-b.center.x, -b.center.y, -b.zmin))


def bb(sh):
    return sh.val().BoundingBox()


def vol(sh):
    try:
        return sh.val().Volume()
    except Exception:
        return 0.0


def overlap(a, b):
    A, B = bb(a), bb(b)
    if A.xmin >= B.xmax or B.xmin >= A.xmax or A.ymin >= B.ymax or B.ymin >= A.ymax or A.zmin >= B.zmax or B.zmin >= A.zmax:
        return 0.0
    return vol(a.intersect(b))


def interference(shapes, tol=0.01, done=None):
    """All-pair overlaps above tol mm3. `done` (set of id pairs) skips pairs of unchanged shapes
    already checked in an earlier pose."""
    names = list(shapes)
    hits = []
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            key = (id(shapes[a]), id(shapes[b]))
            if done is not None:
                if key in done:
                    continue
                done.add(key)
            v = overlap(shapes[a], shapes[b])
            if v > tol:
                hits.append((a, b, v))
    return hits


def dist(a, b):
    return a.val().distance(b.val())


def solve_contact(mouse, jaw):
    """Carriage line at which the straight-stack pads first touch dummy `mouse` (both sides
    symmetric in X), with jaw angles `jaw`. Returns (inner, max pad distance at that inner)."""
    shell, _ = buy_mouse(mouse)
    inner = OPEN_INNER + 6.0
    for _ in range(12):
        dmin, dmax = 1e9, 0.0
        for side, sfx in ((1, "R"), (-1, "L")):
            a1, a2, a3 = jaw.get(sfx, ZERO)
            P = clamp_moving_side(side, inner, a1, a2, a3)
            for ftag, _sy, ptag, _py in PAD_TAGS:
                d = dist(P[f"made_pad_{ftag}{ptag}"], shell)
                dmin, dmax = min(dmin, d), max(dmax, d)
        if dmin < 2e-3:
            return inner, dmax
        inner = round(inner - dmin * 0.995, 4)
    return inner, dmax


def taper_jaw():
    """Fan 1 turned by the dummy's taper so the four pad faces of each side lie on its side."""
    a = DUMMIES["taper"][3]
    return {"R": (-a, (0.0, 0.0), (0.0,) * 4), "L": (a, (0.0, 0.0), (0.0,) * 4)}


def pose_list():
    """(name, carriage line x, slide dy, dummy mouse, jaw angles)."""
    P = []
    inner_off, _ = solve_contact("offset_lens", {})
    inner_tap, _ = solve_contact("taper", taper_jaw())
    for cname, inner, mouse, jaw, slides in (
            ("closed on the 62 mm reference dummy", CLOSED_INNER, "ref62", None, (0.0, -STROKE / 2, -STROKE)),
            ("narrowest, 51 mm dummy", CAR_INNER_MIN, "narrow", None, (0.0, -STROKE)),
            ("full open, 101 mm dummy", OPEN_INNER, "wide", None, (0.0, -STROKE)),
            ("offset lens (5 mm) dummy", inner_off, "offset_lens", None, (0.0, -STROKE)),
            (f"tapered dummy ({DUMMIES['taper'][3]} deg/side), fan 1 turned", inner_tap, "taper", taper_jaw(), (0.0, -STROKE))):
        for dy in slides:
            sname = {0.0: "home", -STROKE: "end"}.get(dy, "mid")
            P.append((f"{cname}, slide {sname}", inner, dy, mouse, jaw))
    return P


def checks(verbose=True):
    fails = []
    report = {}

    def log(msg):
        if verbose:
            print("  ..", msg, flush=True)

    # --- slide stack and mouse rest plane (strip + tape in the gap budget)
    surf_top = CARR[2] + BAR_T + SURF_T
    if abs(TRACK_TOP_Z - surf_top - SURF_GAP) > 1e-9 or not (0.2 <= SURF_GAP <= 1.0):
        fails.append(f"tracking surface {SURF_GAP:.2f} mm below the mouse rest plane (want 0.2-1.0)")
    report["surface_below_rest_mm"] = SURF_GAP
    report["surface_strip_plus_tape_mm"] = (SURF_STRIP, SURF_TAPE)
    # --- solenoid travel: the slide stops take both impacts
    report["plunger_air_gap_home_end_mm"] = (SOL_HOME_GAP, SOL_END_GAP)
    if SOL_END_GAP < 0.8:
        fails.append(f"plunger seats within {SOL_END_GAP} mm of the end stop (want >= 0.8: the stop screw must take the impact)")
    if SOL_STROKE - SOL_HOME_GAP < 0.5:
        fails.append("plunger's own rest stop within 0.5 mm of home (the home stop must take the return impact)")
    report["pin_engagement_mm"] = PIN_ENGAGE
    if PIN_ENGAGE < 4.0 or PIN_TIP_Y < CPL_Y[0]:
        fails.append(f"pin engagement {PIN_ENGAGE} mm in the coupling (want >= 4, inside the block)")
    log("slide stops / coupling")
    for name, dy in (("home", 0.0), ("end", -STROKE)):
        P = build(CLOSED_INNER, dy)
        bar = P["made_slide_bar"][0]
        su = bb(P["buy_surface"][0])
        m = min(su.ymax - 0.0, 0.0 - su.ymin)
        if m < 20.0 or su.xmin > -5 or su.xmax < 5:
            fails.append(f"[{name}] surface margin around the sensor only {m:.1f} mm")
        if abs(su.zmax - surf_top) > 1e-6:
            fails.append(f"[{name}] surface top {su.zmax:.3f} != {surf_top:.3f}")
        mouse_all = P["buy_mouse_placeholder"][0].union(P["buy_mouse_skates"][0])
        if abs(bb(P["buy_mouse_skates"][0]).zmin - TRACK_TOP_Z) > 1e-6:
            fails.append("mouse skates not on the rest plane")
        if dist(mouse_all, P["buy_surface"][0]) < SURF_GAP - 1e-3:
            fails.append(f"[{name}] mouse closer to the surface than {SURF_GAP} mm")
        d_stop = dist(bar, P["buy_stop_screw_m4"][0])
        d_home = dist(bar.intersect(box(-20, 20, -100, 0, -1, CARR[2])), home_stop())     # front tab only
        d_cr = dist(bar, P["made_cradle"][0])
        pl = P["buy_plunger"][0]
        d_pl_cr = dist(pl, P["made_cradle"][0])
        d_pl_sol = dist(pl, P["buy_solenoid_tsn0101b"][0])
        report[f"{name}_stop_screw_gap"] = round(d_stop, 3)
        report[f"{name}_home_stop_gap"] = round(d_home, 3)
        report[f"{name}_bar_to_cradle"] = round(d_cr, 3)
        if name == "home":
            if d_home > 1e-3:
                fails.append(f"[home] bar tab not on the home stop ({d_home:.3f})")
            if abs(d_stop - STROKE) > 1e-3:
                fails.append(f"[home] stop screw gap {d_stop:.3f} != stroke {STROKE}")
        else:
            if d_stop > 1e-3:
                fails.append(f"[end] bar not on the stop screw ({d_stop:.3f})")
            if abs(d_home - STROKE) > 1e-3:
                fails.append(f"[end] travel from home {d_home:.3f} != {STROKE}")
        if d_cr < 0.5:
            fails.append(f"[{name}] bar {d_cr:.3f} mm from the cradle (the cradle is no stop)")
        if d_pl_cr < 0.3 or d_pl_sol < 0.1:
            fails.append(f"[{name}] plunger rubs on the cradle/frame ({d_pl_cr:.3f} / {d_pl_sol:.3f})")
        # pin centred in the coupling bore, bore inside the block
        pb = bb(pl)
        if abs(pb.center.x) > 1e-6 or not (CPL_Z[0] + PIN_D / 2 + 0.5 <= SOL_AXIS_Z <= CPL_Z[1] - PIN_D / 2 - 0.5):
            fails.append("pin bore not inside the coupling block")
        cb = bb(P["buy_mgn7h_carriage"][0])
        if cb.ymin < RAIL_Y[0] + 2 or cb.ymax > RAIL_Y[1] - 2:
            fails.append(f"[{name}] guide carriage off the rail")
        if bb(bar).ymax - CPL_Y[1] - dy > 1e-6:
            fails.append("bar longer than the coupling block")
    # --- slide-start contact (J21): closed at home, open by the full stroke at the end, tip flush
    log("slide-start contact")
    cs = buy_contact_screw()
    csb = bb(cs)
    if abs(csb.ymin - HOME_STOP_Y[0]) > 1e-6:
        fails.append(f"contact screw tip {csb.ymin:.3f} not flush with the bridge face {HOME_STOP_Y[0]}")
    d_c_home = dist(buy_contact_foil(0.0), cs)
    d_c_end = dist(buy_contact_foil(-STROKE), cs)
    report["contact_gap_home_end_mm"] = (round(d_c_home, 3), round(d_c_end, 3))
    if d_c_home > 1e-3 or abs(d_c_end - STROKE) > 1e-3:
        fails.append(f"slide-start contact: gap {d_c_home:.3f} at home (want 0), {d_c_end:.3f} at the end (want {STROKE})")
    d_rail, d_track = dist(cs, buy_rail()), dist(cs, track_body())
    report["contact_screw_to_rail_track_mm"] = (round(d_rail, 3), round(d_track, 3))
    if d_rail < 0.3 or d_track < 0.3:
        fails.append(f"contact screw {d_rail:.3f} mm from the rail, {d_track:.3f} mm from the track (want >= 0.3)")
    if csb.zmax > CARR[2] - 0.3:
        fails.append("contact screw head under the bar: too high")
    fb = bb(buy_contact_foil(0.0))
    if not (fb.xmin <= CONTACT_X - CONTACT_SCREW[0] / 2 and fb.xmax >= CONTACT_X + CONTACT_SCREW[0] / 2
            and fb.zmin <= CONTACT_Z - CONTACT_SCREW[0] / 2 and fb.zmax >= CONTACT_Z + CONTACT_SCREW[0] / 2):
        fails.append("contact foil does not cover the screw tip")
    sl, clamp = CONTACT_SCREW[1], CONTACT_SPACER
    if abs(sl - clamp - (HOME_STOP_Y[1] - HOME_STOP_Y[0])) > 1e-6:
        fails.append("contact screw length - spacer != bridge depth (tip not flush)")
    # solenoid captive front and back (front wall, shim, rear wall), strap preload
    s_sol, s_shim, s_cr = buy_solenoid(), buy_shim(), cradle()
    if dist(s_sol, s_shim) > 1e-3 or dist(s_shim, s_cr) > 1e-3 or SOL_FRONT_Y != CRADLE_FRONT + 4.0:
        fails.append("solenoid not captive front and back (front wall / shim / rear wall)")
    squeeze = FOAM_T - (WALL_TOP - (SOL_Z0 + SOL_BODY[1]))
    report["foam_squeeze_mm"] = round(squeeze, 3)
    if squeeze < 0.2:
        fails.append(f"strap preload: foam squeezed only {squeeze:.2f} mm")
    # --- bar screws on the MGN7H threads (12 x 13), heads under the strip
    log("fasteners")
    d, L, hd, hh = BAR_SCREW
    head_top = CARR[2] + BAR_T - BAR_SCREW_SINK
    tip = head_top - L
    engage = CARR[2] - tip
    report["bar_screw_engagement_mm"] = round(engage, 2)
    if sorted({abs(x) for x, _ in CARR_HOLES}) != [6.0] or sorted({abs(y) for _, y in CARR_HOLES}) != [6.5]:
        fails.append("carriage holes are not the MGN7H 12 x 13 pattern")
    if head_top > CARR[2] + BAR_T - 0.1:
        fails.append("bar screw heads stand above the bar top")
    if not (1.8 <= engage <= CARR_THREAD[1] - 0.2):
        fails.append(f"bar screw engagement {engage:.2f} mm (want 1.8 .. thread depth - 0.2)")
    if overlap(buy_bar_screws(), buy_carriage()) > 0.01 or overlap(buy_bar_screws(), slide_bar()) > 0.01:
        fails.append("bar screws do not fit their holes")
    # holes in the bar line up with the carriage threads
    for x, y in CARR_HOLES:
        probe = cyl_z(1.4, CARR[2] - CARR_THREAD[1] + 0.05, CARR[2] + 0.5, x, y)
        if overlap(probe, buy_carriage()) > 1e-3:
            fails.append(f"bar hole ({x}, {y}) misses the carriage thread")
    fast = []
    for jname, sl, clamp, hole, thread in FASTENERS:
        e = sl - clamp
        fast.append((jname, round(e, 2)))
        dmin = 2.0 if "M2" in jname else 2.5
        if e < dmin or e > hole - 0.3:
            fails.append(f"fastener {jname}: engagement {e:.2f} mm (want {dmin} .. hole depth {hole} - 0.3)")
        if e > thread + (hole - thread) - 0.3:
            fails.append(f"fastener {jname}: tip bottoms out")
    report["fastener_engagement_mm"] = dict(fast)
    for jname, part_t, hole in (("base inserts", BASE_T, M3_INSERT_L), ("fan 1 inserts", PLATE_T, M3_INSERT_L),
                                ("fan 2 pad inserts", PLATE_T, 4.5), ("cradle strap inserts", WALL_TOP, M3_INSERT_L)):
        if hole > part_t - 0.8 or hole < M3_INSERT_LEN + 0.3:
            fails.append(f"{jname}: hole {hole} mm in {part_t} mm stock for a {M3_INSERT_LEN} mm insert")
    # counterbores stay inside their parts
    for pname, part, (x, y) in (("end block", end_block(), ((END_X[0] + END_X[1]) / 2, END_SCREWS_Y[0])),):
        bbp = bb(part)
        if x - CBORE_D / 2 < bbp.xmin + 1.0 or x + CBORE_D / 2 > bbp.xmax - 1.0:
            fails.append(f"{pname}: counterbore breaks through")
    if POST_X[1] - POST_X[0] < M3_INSERT_D + 2.4:
        fails.append("post too thin for its insert")
    # --- carriage nut: drop-in path from above, flats vertical
    log("nut insertion path")
    car = carriage(CLOSED_INNER)
    nut = nut_x(CLOSED_INNER + NUT_FROM_INNER + 0.1)
    worst = 0.0
    dz = 0.0
    while dz <= CAR_Z[1] - SCREW_Z + M6_NUT_AF:
        worst = max(worst, overlap(nut.translate((0, 0, dz)), car))
        dz += 0.5
    report["nut_drop_in_worst_overlap_mm3"] = round(worst, 4)
    if worst > 0.01:
        fails.append(f"M6 nut cannot drop into the carriage trap ({worst:.3f} mm3)")
    nb = bb(nut)
    if nb.ylen > M6_NUT_AF + 0.2 + 1e-6:
        fails.append("nut flats not vertical (across-corners along Y)")
    # lead screw retention stacks
    if not (abs(JAM_X0 + NUT_PAIR + M6_WASHER[1] - END_X[0]) < 1e-9 and abs(KNOB_X0 - M6_WASHER[1] - END_X[1]) < 1e-9):
        fails.append("lead screw retention stack does not close on the end block")
    if OPEN_INNER + CAR_W_X > JAM_X0 - 1.0:
        fails.append("carriage reaches the jam nuts at full open")
    for inner in (CAR_INNER_MIN, CLOSED_INNER, OPEN_INNER):
        nx = inner + NUT_FROM_INNER
        if not (SCREW_TIP_X + 3 <= nx and nx + M6_NUT_H <= JAM_X0 - 1):
            fails.append(f"carriage nut off the lead screw at inner {inner}")
    if SCREW_END_X > KNOB_X0 + KNOB[1] - 2 - 0.5:
        fails.append("lead screw end hits the knob bore bottom")
    # --- clamp range
    report["mouse_width_range_mm"] = (round(2 * (CAR_INNER_MIN - NOSE), 1), round(2 * (OPEN_INNER - NOSE), 1))
    if 2 * (CAR_INNER_MIN - NOSE) > 55 or 2 * (OPEN_INNER - NOSE) < 90:
        fails.append("clamp range does not cover 55-90 mm mice")
    if CAR_INNER_MIN - NOSE < TRACK_W / 2 + 0.5:
        fails.append("pads at the narrowest setting reach over the track lands")
    if NOSE_BOTTOM_Z <= TRACK_TOP_Z:
        fails.append("pad noses would drag on the track")
    if SCREW_TIP_X < max(v[0] for v in DUMMIES.values()) / 2 + 3:
        fails.append("lead screw tip under the widest mouse")
    report["mouse_rear_from_lens_max_mm"] = SOL_FRONT_Y - 0.5
    # --- jaw pivot sweep: every stage to +-JAW_SWING, no part of the stack touches another
    log("jaw pivot sweep")
    A1, A2, A3 = JAW_SWING
    pad_sets = [(A3,) * 4, (-A3,) * 4, (A3, -A3, A3, -A3), (-A3, A3, -A3, A3)]
    n_sweep = 0
    sweep_hits = {}
    for a1, a2b, a2f, a3 in itertools.product((-A1, A1), (-A2, A2), (-A2, A2), pad_sets):
        P = clamp_moving(CLOSED_INNER, a1, (a2b, a2f), a3)
        for a, b2, v in interference(P):
            sweep_hits.setdefault((a, b2), (v, (a1, a2b, a2f, a3)))
        n_sweep += 1
    for (a, b2), (v, ang) in sweep_hits.items():
        fails.append(f"[jaw sweep {ang}] {a} / {b2}: {v:.3f} mm3")
    report["jaw_sweep_poses"] = n_sweep
    report["jaw_swing_deg"] = JAW_SWING
    # --- dummies: pads contact, skates supported, lens over the bar
    log("dummies and skate support")
    tb = track_body()
    support = {}
    for name in DUMMIES:
        shell, skates = buy_mouse(name)
        areas = []
        for s in skates.solids().vals():
            sk = W(s)
            a_total = vol(sk) / SKATE_T
            a_sup = vol(sk.translate((0, 0, -0.05)).intersect(tb)) / 0.05
            areas.append(round(a_sup / a_total, 2))
        support[name] = areas
        if min(areas) < SKATE_MIN_SUPPORT:
            fails.append(f"dummy {name}: a skate stands on the rest plane with only {min(areas) * 100:.0f} % of its area")
        if len(areas) != 4:
            fails.append(f"dummy {name}: {len(areas)} skates")
    report["skate_support_fraction"] = support
    contact = {}
    for name, inner, jaw in (("ref62", CLOSED_INNER, {}), ("narrow", CAR_INNER_MIN, {}), ("wide", OPEN_INNER, {}),
                             ("offset_lens", None, {}), ("taper", None, taper_jaw())):
        shell, _ = buy_mouse(name)
        if inner is None:
            inner, _ = solve_contact(name, jaw)
        dmax = 0.0
        for side, sfx in ((1, "R"), (-1, "L")):
            a1, a2, a3 = jaw.get(sfx, ZERO)
            P = clamp_moving_side(side, inner, a1, a2, a3)
            for ftag, _sy, ptag, _py in PAD_TAGS:
                dmax = max(dmax, dist(P[f"made_pad_{ftag}{ptag}"], shell))
        contact[name] = (round(inner, 3), round(dmax, 3))
        if dmax > 0.05:
            fails.append(f"dummy {name}: a pad is {dmax:.3f} mm off the mouse at contact (inner {inner:.2f})")
    report["pad_contact_inner_and_max_gap"] = contact
    # printed parts fit the H2D
    P = build(CLOSED_INNER, 0.0)
    for n, (sh, _c, kind, _dz, stl) in P.items():
        if kind != "printed" or not stl:
            continue
        b = bb(sh)
        dims = sorted((b.xlen, b.ylen, b.zlen), reverse=True)
        if dims[0] > BED[0] or dims[1] > BED[1] or dims[2] > BED[2]:
            fails.append(f"{n} {dims} does not fit the H2D")
    report["base_mm"] = (BASE_X[1] - BASE_X[0], BASE_Y[1] - BASE_Y[0], BASE_T)
    # --- all-pairs overlaps in every pose
    n_poses = 0
    done = set()
    keep = []
    for name, inner, dy, mouse, jaw in pose_list():
        log(f"overlaps: {name}")
        P = build(inner, dy, mouse, jaw)
        sh = {n: v[0] for n, v in P.items()}
        keep.append(sh)
        for a, b2, v in interference(sh, done=done):
            fails.append(f"[{name}] overlap {a} / {b2}: {v:.3f} mm3")
        n_poses += 1
    report["poses_checked"] = n_poses
    return fails, report


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    fails, report = checks()
    print(json.dumps(report, indent=1))
    if fails:
        print("FAIL:\n  " + "\n  ".join(fails))
        sys.exit(1)
    print("checks OK")
    if args.check:
        return
    parts = build()
    for d in ("parts", "stl", "section"):
        os.makedirs(os.path.join(OUT, d), exist_ok=True)
    assy = cq.Assembly(name="sensor_jig")
    render = {}
    for n, (shape, ck, kind, dz, stl) in parts.items():
        assy.add(shape, name=n, color=cq.Color(*COL[ck]))
        cq.exporters.export(shape, os.path.join(OUT, "parts", n + ".stl"), tolerance=0.03, angularTolerance=0.2)
        render[n] = {"color": COL[ck], "kind": kind, "explode_dz": dz}
        if stl:
            cq.exporters.export(print_pose(stl, shape), os.path.join(OUT, "stl", stl + ".stl"), tolerance=0.02, angularTolerance=0.15)
    assy.save(os.path.join(OUT, "sensor_jig_assembly.step"))
    # section x <= 0 of the center module for the close-up (camera on +X)
    half = box(-200, 0.0, -200, 200, -20, 100)
    for n in ("made_base", "made_track_body", "made_slide_bar", "buy_bar_screws_m2", "buy_surface", "buy_mgn7h_rail",
              "buy_mgn7h_carriage", "buy_stop_screw_m4", "buy_nut_m4", "made_cradle", "made_strap", "buy_foam", "buy_shim",
              "buy_solenoid_tsn0101b", "buy_plunger", "buy_mouse_placeholder", "buy_mouse_skates"):
        cut = parts[n][0].intersect(half)
        if vol(cut) > 1e-6:
            cq.exporters.export(cut, os.path.join(OUT, "section", n + ".stl"), tolerance=0.02, angularTolerance=0.15)
    with open(os.path.join(OUT, "parts", "render.json"), "w") as f:
        json.dump(render, f, indent=1)
    print("wrote", OUT)


if __name__ == "__main__":
    main()
