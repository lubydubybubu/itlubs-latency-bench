"""Shared dimensions for the sensor (motion) latency jig (mm). See ../README.md.

Frame: origin = the point the mouse sensor looks at, on the base plate top surface (Z = 0).
X = clamp axis (left/right, the two knobs), Y = slide axis (+Y = back, where the solenoid is),
Z up. Positions are the "home" pose: slide at rest against its home stop, clamps closed on
the placeholder mouse. jig.py moves the slide group and the clamp groups for the other poses.

Dimensions marked [photo] were measured on the owner's top photo, scale from the keyboard
(19.05 mm key pitch = 142 px at full resolution, so about 7.5 px/mm at keycap height; the jig
top is 20-30 mm lower, so the jig scale is a few % smaller). Expect +-5 %. [label] = printed on
the solenoid. [owner] = told by the owner. [datasheet] = from the part drawing. [assumed] = not
measured yet, check on the real part. [chosen] = design choice of this model, not in the photo.
"""

# --- printer (Bambu Lab H2D, single-nozzle volume, a few mm margin) -----------------------
BED = (320.0, 300.0, 300.0)

# --- base plate (one piece: keeps the three modules aligned) [chosen] --------------------
BASE_X = (-152.0, 152.0)       # 304 mm; photo: end block to end block about 300-310 [photo]
BASE_Y = (-82.0, 112.0)        # front edge to behind the solenoid
BASE_T = 6.0
FOOT_H = 4.0                   # 10 x 4 mm rubber bumpers: knob bottom and screw heads stay above the desk
FOOT_XY = ((-140.0, -72.0), (140.0, -72.0), (-140.0, 102.0), (140.0, 102.0))   # 4 rubber feet (bought)

# --- heat-set inserts and screws (holes for PETG/PLA) -------------------------------
# Short M3 inserts (M3 x 4, e.g. CNC Kitchen "short" / generic M3x4x4.6): every M3 hole is 1 mm
# deeper than the insert so it seats flush with room for displaced plastic; all M3 holes are in
# >= 6 mm stock. FASTENERS below lists every screwed joint; --check verifies engagement and that
# no screw tip reaches a hole bottom.
M3_INSERT_D, M3_INSERT_LEN, M3_INSERT_L = 4.0, 4.0, 5.0   # hole d, insert length, hole depth
M3_SHORT_LEN, M3_SHORT_L = 3.0, 3.4      # M3 x 3 insert (coupling set screw), hole depth
M2_INSERT_D, M2_INSERT_LEN, M2_INSERT_L = 3.2, 4.0, 5.0   # M2 x 4 insert (MGN7 rail screws)
M3_CLEAR, M3_HEAD_D, M3_HEAD_H = 3.4, 5.5, 3.0          # DIN 912 head
M3_LOWHEAD_H = 2.0                                       # DIN 7984 low head (fan 2 pivots)
M3_WASHER = (7.0, 0.5)                                   # DIN 125 M3 (OD, t)
CBORE_D = 6.5
M6_CLEAR = 6.6
M6_NUT_AF, M6_NUT_H = 10.0, 5.0         # DIN 934
M6_WASHER = (12.0, 1.6)                 # DIN 125 M6 (OD, t)
FIT_SLIDE = 0.3                          # printed-to-printed / printed-to-steel sliding clearance (diametral)
PIVOT_SLEEVE = (4.0, 0.2)                # brass tube 4 OD x 3.1 ID cut to length; hole = OD + 0.2

# --- slide (center module) -----------------------------------------------------------
# The photo shows a 13 mm wide bar running front-back in a ~50 mm wide track, between two
# side lands; the mouse is held by the jaws over it [photo]. This model keeps that and puts
# the bar on a miniature linear guide (low friction, no rattle) [chosen].
TRACK_W = 50.0                   # [photo] ~50
TRACK_Y = (-80.0, 61.0)          # front wall .. rear end
TRACK_TOP_Z = 12.0               # side lands = mouse rest plane (the mouse skates stand here)
FRONT_WALL_Y = (-80.0, -70.0)
CHANNEL_W = 20.0                 # bar 18 + 2 x 1 mm
# stationary skate supports: the lands widen to +-WING_X in front of and behind the clamp
# carriages (|y| >= WING_Y0), so corner skates of wide mice stand on the rest plane too. Each wing
# has 2 M3 inserts with flush M3 x 4 set screws: turn one up (<= 1 mm) to level a rocking mouse.
WING_X = 46.0
WING_Y0 = 47.0
WING_SCREWS = ((32.0, 54.0), (42.0, 54.0), (32.0, -56.0), (42.0, -56.0))   # mirrored to -X
RAIL = (7.0, 5.0)                # MGN7 rail width, height [datasheet]
RAIL_Y = (-52.5, 52.5)           # 105 mm rail (cut), 15 mm hole pitch, M2
RAIL_HOLES_Y = tuple(-45.0 + 15.0 * k for k in range(7))     # -45 .. 45
RAIL_CBORE_DEPTH = 2.3           # head counterbore in the MGN7 rail [datasheet]
CARR = (17.0, 30.8, 8.0)         # MGN7H carriage width, length, assembly height H [datasheet]
# MGN7H mounting holes: B = 12 across the rail, C = 13 along it, M2 x 2.5 deep [datasheet:
# LDO MGN7 drawing; Hiwin MGN7H B 12 / C 13]
CARR_HOLES = ((-6.0, -6.5), (6.0, -6.5), (-6.0, 6.5), (6.0, 6.5))
CARR_THREAD = (2.0, 2.5)         # M2, thread depth
BAR_W, BAR_T = 18.0, 3.0         # printed slide bar on the carriage
# bar screws: M2 x 5 countersunk (ISO 10642, head 3.8 x 1.2) with the head 0.2 below the bar top,
# so nothing stands proud under the tracking strip; 2.2 mm thread engagement in the 2.5 mm holes.
BAR_SCREW = (2.0, 5.0, 3.8, 1.2)  # d, length incl. head, head d, head height
BAR_SCREW_SINK = 0.2
BAR_Y = (-66.0, 61.0)            # home position
# tracking surface: white paper / mousepad cloth 0.35 mm on 0.15 mm double-sided tape. The
# 0.5 mm gap to the rest plane is measured from the strip top, tape included.
SURF_STRIP, SURF_TAPE = 0.35, 0.15
SURF_T = SURF_STRIP + SURF_TAPE
SURF_Y = (-50.0, 50.0)
SURF_GAP = TRACK_TOP_Z - (CARR[2] + BAR_T + SURF_T)          # = 0.5: surface below the mouse rest plane

# stroke: two hard stops in the track make the travel repeatable [chosen]. Home stop = a bridge
# across the channel behind the bar's front tab; end stop = an M4 set screw in the front wall.
STROKE = 2.0
STOP_SCREW = (4.0, 16.0)         # M4 x 16 set screw in an M4 insert (hole 5.6) through the front wall
STOP_Z = 4.5                     # stop screw axis height (tab centre)
TAB_Y = 8.0                      # bar front tab (takes the stop screw and the home stop)
TAB_Z = (1.0, 8.0)               # below the bar (bar Z 8..11): tab + bar = Z 1..11
HOME_STOP_Y = (BAR_Y[0] + TAB_Y, BAR_Y[0] + TAB_Y + 4.0)     # bridge -58..-54 (rail starts at -52.5)
HOME_STOP_TOP = TAB_Z[1] - 0.4   # the bar passes 0.4 mm over it
# slide-start contact (board v1.1 J21 "슬라이드 시작", end-to-end sensor latency, README 1.3) [chosen]:
# closed while the tab rests on the home stop, open from the first micrometres of travel. Bridge side:
# M3 x 5 brass pan-head screw from the rear into an M3 heat-set insert through the bridge, solder
# lug + washer (CONTACT_SPACER) under the head; the flat tip is flush with the bridge face (set with
# washers / 0.1 mm shims). Tab side: a copper-foil pad (conductive adhesive) in a 0.1 mm pocket of
# the tab's rear face, wrapped under the tab to a flexible GND wire. Beside the rail (x 6.75): the
# head clears the rail and the channel wall by 0.5 mm.
CONTACT_X, CONTACT_Z = 6.75, STOP_Z
CONTACT_SCREW = (3.0, 5.0, 5.5, 2.4)    # M3 x 5 pan head (ISO 7045): d, length, head d, head height
CONTACT_SPACER = 1.0                    # solder lug 0.5 + washer 0.5 under the head
CONTACT_FOIL_T = 0.1                    # copper foil tape incl. adhesive (pocket depth)
CONTACT_FOIL_X = (CONTACT_X - 2.25, BAR_W / 2)   # to the tab's side edge (wraps under the tab)
CONTACT_FOIL_Z = (TAB_Z[0] + 0.5, TAB_Z[1] - 0.5)

# --- solenoid TSN0101B [label: 12 VDC, 1.2 A, 3 kg, stroke 10 mm] --------------------------
# Push and return [owner]: the slide is coupled rigidly to the plunger. Energised, the plunger is
# pulled into the coil and the push pin drives the slide forward (-Y) onto the stop screw;
# de-energised, the solenoid pulls the pin back (its own plunger return) and the coupling pulls
# the slide back onto the home stop. There is no separate return spring in the jig.
SOL_BODY = (19.5, 16.0, 33.0)    # W x H x L frame: W and L [photo] +-1.5; H assumed (side not visible)
SOL_FRONT_Y = 66.0               # front face (push side)
SOL_POCKET = 2.0                 # the solenoid sits 2 mm deep in a base pocket: pin axis below the bar
SOL_AXIS_Z = -SOL_POCKET + SOL_BODY[1] / 2                    # 6.0
PIN_D = 3.0                      # push pin [assumed]
SOL_STROKE = 10.0                # [label]: plunger air gap fully out (free rest) .. 0 (seated)
# the slide's stops hold the plunger inside its own travel, so the stops take both impacts:
# at home the plunger air gap is SOL_HOME_GAP (its own rest stop stays 7 mm away, the return
# is preloaded), at the end of the stroke 1.0 mm is left before it would seat on the pole.
SOL_HOME_GAP = 3.0
SOL_END_GAP = SOL_HOME_GAP - STROKE                          # 1.0
PIN_OUT_REST = 4.0               # pin length out of the front face at free rest [assumed]
PIN_OUT_HOME = PIN_OUT_REST + (SOL_STROKE - SOL_HOME_GAP)    # 11.0 at home
PLUNGER_D, PLUNGER_OUT_REST = 7.0, 10.0   # rear plunger end out of the frame at free rest [assumed]
PLUNGER_OUT_HOME = PLUNGER_OUT_REST - (SOL_STROKE - SOL_HOME_GAP)   # 3.0: set at assembly
# coupling: a block under the bar's rear end (behind the rail end) with a blind bore for the pin
# and an M3 x 3 set screw from the top in an M3 x 3 insert, tightened onto the pin.
CPL_Y = (55.0, BAR_Y[1])         # block, home position
CPL_Z = (1.0, CARR[2] + BAR_T)
PIN_ENGAGE = 5.0                 # pin depth in the bore at home (bore 5.5 deep)
CPL_SET_Y = 58.5
CPL_SET = (3.0, 3.0)             # M3 x 3 set screw
CRADLE_WALL = 6.0
CRADLE_FRONT_TOP = TRACK_TOP_Z - 0.5   # front wall under the rest plane: long mice overhang it
SOL_SHIM = 0.2                   # steel/brass shim between the solenoid and the rear wall (axial play 0)
STRAP_Y = (74.0, 92.0)
STRAP_T = 4.0
FOAM_T, FOAM_SQUEEZE = 1.0, 0.3  # 1 mm foam strip, squeezed 0.3 by the strap (preload on the solenoid)

# --- clamp (one side; the other is mirrored) ----------------------------------------
# A knob turns a lead screw that moves a carriage on two rails toward the center; the carriage
# carries a self-equalising stack of fan-shaped (half-disc) jaw plates with soft pads [photo].
# The screw is an M6 threaded rod with a nut trapped in the carriage [chosen: printed threads
# wear; the knob stays printed].
ROD_D = 6.0                      # 2 steel guide rods per side
ROD_Y = 32.0                     # +-Y
ROD_Z = 7.0                      # guide rod axis (low: the posts stay under the mouse rest plane)
SCREW_Z = 13.0                   # lead screw axis (high enough for the 40 mm knob over the desk)
POST_TOP = 11.5
POST_X = (26.0, 33.0)            # inner rod posts (two small blocks per side), screwed from below
POST_W = 12.0
POST_SCREW_Y = 41.5
END_X = (140.0, 152.0)           # end block (screw bearing)
END_W = 96.0
END_H = 22.0
CAR_W_X = 50.0                   # carriage X length [photo] ~51
CAR_Y = 45.0                     # +-Y [photo: carriage plate about 90-95 long]
CAR_Z = (2.0, 22.0)
NUT_FROM_INNER = 32.0            # nut trap position in the carriage (from its inner face)
SCREW_TIP_X = 62.0               # lead screw end (fixed; the carriage rides along it), outside the widest mouse
KNOB = (40.0, 20.0)              # knob OD, length [photo] ~40
KNOB_FLUTES = 10
# lead screw axial retention (the rod turns with the knob, the end block holds it):
# inside: washer + two M6 nuts locked against each other (threadlocker) on the rod;
# outside: washer + two locked M6 nuts in the knob's hex pocket, flush with the knob face.
NUT_PAIR = 2 * M6_NUT_H

# jaw stack (whiffletree): 1 large fan on the carriage, 2 medium fans on it, 4 pads [photo]
PLATE_T = 6.0
FAN1_R = 44.0                    # [photo] ~45
FAN1_PIVOT_BACK = 10.0           # fan 1 turns about a point 10 mm behind the carriage line
FAN2_R, FAN2_Y = 17.0, 22.0      # [photo]
FAN2_PIVOT_BACK = 6.0
PAD_R, PAD_Y = 7.5, 10.0         # pads at FAN2_Y +- PAD_Y [photo: pad ~13-14 wide]
PAD_PIVOT_BACK = 4.0
NOSE = 8.0                       # pad face stands this far out of the carriage line toward the mouse
# relief so the turning stages never drive a nose corner into the stack: the nose back face is
# NOSE_RELIEF in front of the carriage line, fan 1's flat edge FAN1_SETBACK behind it and the
# carriage's top inner edge (Z >= CAR_STEP_Z) CAR_STEP behind it. The pivot sweep in --check
# runs every stage to +-JAW_SWING without contact.
NOSE_RELIEF = 2.5
FAN1_SETBACK = 2.0
CAR_STEP, CAR_STEP_Z = 3.5, 12.0
JAW_SWING = (3.0, 5.0, 8.0)      # deg: fan 1, fan 2, pads (working envelope)
NOSE_BOTTOM_Z = TRACK_TOP_Z + 1.0
RIB_PITCH, RIB_DEPTH = 3.0, 0.8  # horizontal grooves on the pad face (TPU)
FAN1_Z = (CAR_Z[1], CAR_Z[1] + PLATE_T)
FAN2_Z = (FAN1_Z[1], FAN1_Z[1] + PLATE_T)
PAD_Z = (FAN2_Z[1], FAN2_Z[1] + 4.0)

# carriage inner face (= carriage line) is NOSE behind the pad face
CAR_INNER_MIN = POST_X[1] + 0.5                 # 33.5: carriage on the inner posts
CAR_INNER_MAX = END_X[0] - CAR_W_X - 2.0        # 88: carriage near the end block
CLAMP_LIMIT = 25.0                              # used travel window (CAR_INNER_MIN .. +25)

# --- placeholder mice (shell + 4 skates) -------------------------------------------
MOUSE = (62.0, 118.0, 24.0)      # W x L x H of the reference dummy (typical 60-65 wide)
SKATE_T = 0.6                    # PTFE skates: their bottoms stand on the rest plane
MOUSE_Y0 = 0.0                   # sensor lens on the slide axis at Y = 0
MOUSE_SENSOR_Y = 0.0             # lens position in the mouse (from its centre)
# check dummies: (name, width, length, lens offset from centre in Y, taper deg per side)
DUMMIES = {
    "ref62": (62.0, 118.0, 0.0, 0.0),
    "narrow": (2 * (CAR_INNER_MIN - NOSE), 112.0, 0.0, 0.0),
    "wide": (2 * (CAR_INNER_MIN + CLAMP_LIMIT - NOSE), 128.0, 0.0, 0.0),
    "taper": (62.0, 120.0, 0.0, 2.5),
    "offset_lens": (64.0, 120.0, 5.0, 0.0),
}
SKATE_MIN_SUPPORT = 0.5          # each skate stands on the rest plane with >= 50 % of its area

# --- fastener stack (all M3 unless noted) ----------------------------------------
# (joint, screw length, clamped length under the head, hole depth below the clamped part,
#  thread length available in that hole (insert))
FASTENERS = (
    ("track -> base, M3 x 8", 8.0, 4.0, M3_INSERT_L, M3_INSERT_LEN),
    ("end block -> base, M3 x 8", 8.0, 5.0, M3_INSERT_L, M3_INSERT_LEN),
    ("post <- base from below, M3 x 6", 6.0, BASE_T - (M3_HEAD_H + 0.2), M3_INSERT_L, M3_INSERT_LEN),
    ("cradle flange -> base, M3 x 8", 8.0, 4.0, M3_INSERT_L, M3_INSERT_LEN),
    ("strap -> cradle, M3 x 8", 8.0, STRAP_T, M3_INSERT_L, M3_INSERT_LEN),
    ("fan 1 pivot -> carriage, M3 x 10", 10.0, M3_WASHER[1] + PLATE_T + 0.1, M3_INSERT_L, M3_INSERT_LEN),
    ("fan 2 pivot -> fan 1, M3 x 8 low head", 8.0, M3_WASHER[1] + (PLATE_T - (M3_LOWHEAD_H + M3_WASHER[1] + 0.2)) + 0.1,
     M3_INSERT_L, M3_INSERT_LEN),
    ("pad pivot -> fan 2, M3 x 8", 8.0, M3_WASHER[1] + 4.0 + 0.1, 4.5, M3_INSERT_LEN),
    ("rail -> base, M2 x 6", 6.0, RAIL[1] - RAIL_CBORE_DEPTH, M2_INSERT_L, M2_INSERT_LEN),
)
