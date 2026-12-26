"""Generate the minimal desktop case (desk enclosure for the minimal wireless build: bare Heltec V4 + BME280 module, optional GNSS).

Revision 3: split into parts that each print flat with (almost) no supports. Own design (CERN-OHL-P);
geometry constants and conventions reused from case_minimal.py (imported, not copied).

Parts (print orientation in brackets)
  case-front    tilted Heltec shell: the box the Heltec V4 sits in, 60 deg front panel      [back wall down]
  lid-front     front panel with display window, PRG / RST pin guides                         [outside up, flipped]
  case-base     battery tub + rear compartment + GNSS posts (generic 1x18650 holder)         [desk-down]
  battery-door  3 mm door in the floor of the base, presses the holder with pads             [flat]
  gnss-cap      cap over the GNSS module (plate + skirt, 45 deg louvres)                     [top face down]
  bme-chamber   ventilated BME280 outrigger, 8 mm air gap beside the shell                   [floor down]
  lid-bme       closed roof of the outrigger chamber                                         [flipped]
  button-pin-*  PRG / RST push pins                                                          [upright]

Concept
  * Wedge: the front panel (carries the display window, = front lid) leans back 30 deg from vertical
    (60 deg from the desk). The Heltec lies parallel to it, display towards the user, USB-C and the
    PRG / RST pins on the left side wall. The shell is a plain box, tilted: its back wall is a ramp in the
    desk frame. The base is cast against that ramp (the ramp face looks upwards, so it prints without support).
  * Shell and base meet on the ramp plane: three M2.5 self-tapping screws go from inside the shell (Heltec out)
    through the shell floor into triangular ribs in the base.
  * Base: battery bay for ONE generic 18650 holder with wire leads (78 x 21.5 x 19 incl. tolerance), no screws:
    crush ribs on the long walls; the door presses the holder up with 0.5 mm pads against the 45 deg vault of the
    pocket ceiling (the vault replaces the flat 22 mm bridge). CELLS=2 (two side by side) is parametrised but
    not validated. The flat top of the base carries the GNSS module posts and the cap posts.
  * Top: GNSS cap (patch up, 2.4 mm top plate) over the module; louvres in the skirt. The 868 MHz SMA and the
    optional R-SMA knock-out sit in the sloping top wall of the shell (antennas lean 30 deg back).
  * BME280: separate outrigger beside the LEFT wall of the shell, 8 mm air gap, so the sensor wires are short
    (direct path through the left wall; J3 pins 1/2 are 5 mm from it). Indoors the case and the charging cell warm
    up, the sensor must not measure that: own chamber, 8 mm air gap (open top, bottom, front, back), two arms
    plus the wire tube bridge it, chamber floor >= 10 mm above the desk, louvres on sides + back, slots in the
    floor, closed roof lid. The card (soldered wires, no header / Dupont on the BME side) stands vertical in side
    rails, wire edge DOWN; the wires leave at its bottom edge into a 6 x 3 tube straight to the shell wall.
    Two M2.5 screws go from inside the shell (through the left wall) into the arms.

Print-friendliness rules used: no flat ceilings wider than 15 mm (45 deg vaults / roofs instead), holes in
walls as teardrops (apex up in the PRINT orientation), cantilevers get a 45 deg underside, hanging bosses get a
45 deg gusset.

Frame (assembly): X right (USB-C end = x 0 on the left, seen from the user), Y away from the user (front of
the wedge y = 0), Z up. The desk is Z = 0.
Local "board frame" of the Heltec shell (as in case_minimal): X right, Y up the slope, Z out of the face.
"""

import argparse
import json
import math
import sys
from functools import reduce
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import case_minimal as M  # noqa: E402,F401
from case_minimal import (  # noqa: E402,F401
    WALL, LID_T, LIP_H, LIP_T, LIP_GAP, CORNER_R, HL, HW, HT, PIN1_X, PITCH, HDR_PLASTIC, PIN_LONG,
    DUPONT, BEND, USB_GAP, SIDE_GAP, ABOVE, WIRED, SADDLES, SLOT_W, SLOT_CLEAR, CAP, SADDLE_W, RIB_GAP,
    BUTTONS, BTN_H, PIN_D, PIN_HOLE, FOOT_D, FOOT_H, GUIDE_OD, GUIDE_H, WINDOW, WINDOW_CHAMFER, OLED_H,
    SKIRT_GAP, SKIRT_WALL, COVER_POCKET, USB_Z_ABOVE, SMA_D, SMA_NUT, WIFI_HOLE_D, WIFI_SKIN,
    WIFI_NUT, GNSS_L, GNSS_W, GNSS_T, GNSS_LID_GAP, POST_R, LOUVRE_T, GAP, EH0, BX0, BX1, BY0, BY1,
    ROWS, HZ, D, USB_Y, USB_ZC, FOOT_Z, PIN_LEN, pin_x, button_xy, render)

OUT = HERE / "minimal-desktop"
STEM = "universal-weather-node-minimal-desktop"
PARTS_NOW = ("case-front", "lid-front", "case-base", "battery-door", "gnss-cap", "bme-chamber", "lid-bme",
             "button-pin-prg", "button-pin-rst")

# --- screws: M2.5 self-tapping --------------------------------------------------------------------
PILOT_D, PILOT_DEPTH, SCREW_CLEAR, HEAD_D, HEAD_H = 2.1, 10.0, 2.7, 4.8, 1.8
USB_OPEN = (14.0, 9.0)     # Y x Z: typical USB-C plug overmould 12 x 7 plus 1 mm all round
MIN_WALL = 1.6
BRIDGE_MAX = 15.0          # flat ceilings up to this span print without support

# --- wedge --------------------------------------------------------------------------------------
TILT = 60.0                                   # front panel angle from the desk
SIN, COS = math.sin(math.radians(TILT)), math.cos(math.radians(TILT))
EW = 82.0                                     # inner width (holder 78 + switch 3.5 + 0.5)
LOCAL_D = D + LID_T                           # perpendicular depth of the shell incl. lid (35.0)
ZS = LOCAL_D * COS                            # slope bottom edge height (lowest shell corner on the desk)
T_TOP = EH0 + 2 * WALL                        # slope length (33.2)
H = ZS + T_TOP * SIN                          # overall height of the shell = top front edge
YT = T_TOP * COS                              # slope top edge (y)
Y_DESK = LOCAL_D * SIN                        # where the shell's back-bottom edge meets the desk
LY0 = WALL * COS + LOCAL_D * SIN              # image of the local origin (yl=0, zl=0): y
LZ0 = ZS + WALL * SIN - LOCAL_D * COS         # z


def dpt(x, yl, zl):
    """Local board frame -> desk frame (point)."""
    return (x, LY0 + yl * COS - zl * SIN, LZ0 + yl * SIN + zl * COS)


YR = dpt(0, EH0 + WALL, 0)[1]                 # y of the shell's top back corner (= start of the base top)
ZT = dpt(0, EH0 + WALL, 0)[2]                 # z of that corner = height of the flat base top (28.75)
RAMP_GAP = 0.1                                # base ramp stands 0.1 mm back from the shell floor
RAMP0 = (Y_DESK + RAMP_GAP, 0.0)
RAMP1 = (YR + RAMP_GAP, ZT)


def ramp_z(y):
    return (y - RAMP0[0]) * (RAMP1[1] - RAMP0[1]) / (RAMP1[0] - RAMP0[0])


# --- battery bay (generic 1x18650 holder with leads, no screws) ----------------------------------
CELLS = 1
HOLDER = (78.0, 21.5, 19.0)                   # X, Y per cell, Z incl. tolerance (clones vary; leads exit at one short end)
HOLDER_X0 = 3.7                               # holder left end (the switch sits in the 3.5 mm left of it)
DOOR_T = 3.0
BAY_Z1 = DOOR_T + HOLDER[2]                   # holder top; the vault starts here
BAY_Y0 = 47.0                                 # pocket front
RIB_PROTRUDE, RIB_W = 0.6, 3.0                # crush ribs on both long walls: pocket 22.0 - 1.2 = 20.8 < 21.5
PAD = (8.0, 6.0, 0.5)                         # door pads (preload)
DOOR_BOSS_R, DOOR_BOSS_H = 2.7, 9.0
SWITCH_BODY = (3.5, 8.6, 3.6)                 # X (depth), Y (slide), Z   SS12D00-type
SWITCH_SLOT = (4.5, 2.0)                      # actuator slot Y x Z in the wall
SWITCH_Z = 13.0
SWITCH_DY = 16.0                              # switch position behind the pocket front (clear of the BME outrigger)
LEAD_X, LEAD_Z, LEAD_R = 2.8, 14.0, 2.25      # battery lead: bay -> shell floor (SH1.25 at the USB end)
LEAD_FLOOR_YL = 13.8                          # shell floor hole (local y) = where the ramp is at z ~ 14
FOOT_DIA, FOOT_DEPTH = 8.0, 1.0
RIB_XS = (20.0, 41.0, 62.0)                   # shell -> base screw ribs
RIB_W_X = 6.0
RIB_YL = 8.0                                  # screw line on the shell floor (local y)
RIB_PILOT = 7.5                               # pilot depth below the ramp plane (M2.5 x 10 incl. 2.4 mm floor)

# --- GNSS bay + antennas (top) -------------------------------------------------------------------
POST_H = 2.5                                  # module posts on the base top
CAP_Y0 = YR + 0.5                             # cap front outer face (clear of the shell's top back corner)
GNSS_X0 = 2.4
GNSS_Y0 = 50.5
RIDGE_SIDES = True                            # 1.6 mm alignment ridges on the base top, inside the cap skirt
ANT_X, SMA_ZL, RSMA_ZL = 68.0, 8.0, 22.0      # SMA / R-SMA bulkheads in the shell's sloping top wall (x, local z)
GNSS_CABLE = (58.0, 6.0)                      # TODO V4 GNSS connector position unknown: cable hole in the top wall (x, local z)

# --- BME280 outrigger (card with soldered wires) ---------------------------------------------------
BME_CARD = (13.5, 3.5, 16.5)                  # X, Y (thickness incl. chip), Z: covers 4- and 6-pin GY-BME280
BME_AIR = 6.0                                 # clear air around the card
CH_IW = BME_CARD[0] + 2 * BME_AIR             # chamber inner width 25.5
WIRE_SLOT = (6.0, 3.0)                        # width x height
TUBE_WALL = 2.0
CARD_SLOT = 1.2                               # card edge depth in the rail slot
LOUVRE_PITCH = 4.5
CP_R = 2.7
# the BME wires leave the shell through its LEFT wall (local x = 0) -- tube hole, and two screw arms
TUBE_L = (12.5, 7.0)                          # local (y, z) of the wire hole in the left wall
ARMS_L = ((22.0, 7.0), (24.0, 16.0))          # local (y, z) of the two screws through the left wall
ARM_W = 6.0                                   # arm cross-section (square)
HOLE_TEAR_R = 3.2                             # wire hole in the shell wall (circle contains the 6 x 3 tube slot)
TUN_X_Y = dpt(0, *TUBE_L)[1]                  # tube axis, desk y
TUN_Z = dpt(0, *TUBE_L)[2]                    # tube axis, desk z
BME_BOT = TUN_Z + 2.0                         # card bottom (wire edge); wires drop 2 mm into the tube
CH_FLOOR_Z = BME_BOT - BME_AIR - WALL         # chamber bottom above the desk (>= 10)
BME_TOP = BME_BOT + BME_CARD[2]
CH_TOP_IN = BME_TOP + BME_AIR                 # inner top (roof lid underside)
CH_Y_CENTER = 41.2                            # chamber centre along the desk y (clear of the USB plug, short of the switch)
CH_X_FRONT = -WALL - GAP                      # chamber front outer face (8 mm air gap to the left wall)

# --- derived (depend on CELLS) ---------------------------------------------------------------------
BAY_D = 22.0
BOSS_FY = BOSS_RY = RECESS_Y0 = RECESS_Y1 = YB = 0.0


def derive():
    global BAY_D, BOSS_FY, BOSS_RY, RECESS_Y0, RECESS_Y1, YB
    BAY_D = 22.0 + (CELLS - 1) * HOLDER[1]
    BOSS_FY = BAY_Y0 - WALL - DOOR_BOSS_R + 0.5
    BOSS_RY = BAY_Y0 + BAY_D + WALL + DOOR_BOSS_R - 0.5
    RECESS_Y0 = BOSS_FY - DOOR_BOSS_R - 0.6
    RECESS_Y1 = BOSS_RY + DOOR_BOSS_R + 0.6
    YB = RECESS_Y1 + WALL                      # rear wall outer face of the base


def generate(output, cells):
    global CELLS
    CELLS = cells
    derive()
    from build123d import (Align, Axis, Box, Compound, Cylinder, Location, Plane, Polygon,
                          Rectangle, Vector, export_step, export_stl, extrude, fillet)
    import numpy as np
    import trimesh

    CEN, MIN_, MAX_ = Align.CENTER, Align.MIN, Align.MAX

    def block(x0, x1, y0, y1, z0, z1):
        return Box(x1 - x0, y1 - y0, z1 - z0, align=(MIN_, MIN_, MIN_)).moved(Location((x0, y0, z0)))

    def zcyl(x, y, r, z0, z1):
        return Cylinder(r, z1 - z0, align=(CEN, CEN, MIN_)).moved(Location((x, y, z0)))

    def ycyl(y0, y1, x, z, r):
        c = Cylinder(r, y1 - y0, align=(CEN, CEN, MIN_))
        return c.rotate(Axis.X, -90).moved(Location((x, y0, z)))

    def xcyl(x0, x1, y, z, r):
        c = Cylinder(r, x1 - x0, align=(CEN, CEN, MIN_))
        return c.rotate(Axis.Y, 90).moved(Location((x0, y, z)))

    def yslot(y0, y1, cx, cz, w, h):
        s = block(cx - (w - h) / 2, cx + (w - h) / 2, y0, y1, cz - h / 2, cz + h / 2)
        for x in (cx - (w - h) / 2, cx + (w - h) / 2):
            s += ycyl(y0, y1, x, cz, h / 2)
        return s

    def slot_area(w, h):
        return (w - h) * h + math.pi * (h / 2) ** 2

    def tear0(length, r, sign):
        """Teardrop hole along +Y from y = 0, centred in X / Z, apex (45 deg point) towards sign * Z."""
        c = Cylinder(r, length, align=(CEN, CEN, MIN_)).rotate(Axis.X, -90)
        diamond = Box(2 * r, length, 2 * r, align=(CEN, MIN_, CEN)).rotate(Axis.Y, 45)
        half = Box(4 * r, length + 2, 2 * r, align=(CEN, MIN_, MIN_ if sign > 0 else MAX_)).moved(Location((0, -1, 0)))
        return c + (diamond & half)

    def tear_y(y0, y1, x, z, r, sign=1):
        return tear0(y1 - y0, r, sign).moved(Location((x, y0, z)))

    def tear_x(x0, x1, y, z, r, sign=1):
        return tear0(x1 - x0, r, sign).rotate(Axis.Z, -90).moved(Location((x0, y, z)))

    def rbox(outline, z0, z1, r=CORNER_R):
        x0, x1, y0, y1 = outline
        return fillet(block(x0, x1, y0, y1, z0, z1).edges().filter_by(Axis.Z), r)

    def to_desk(shape):
        """Local board frame -> desk frame."""
        return shape.rotate(Axis.X, TILT).moved(Location((0, LY0, LZ0)))

    def prism_yz(pts, x0, x1):
        """Polygon given in (y, z), extruded along X from x0 to x1."""
        area2 = sum(pts[i][0] * pts[(i + 1) % len(pts)][1] - pts[(i + 1) % len(pts)][0] * pts[i][1] for i in range(len(pts)))
        pts = list(pts) if area2 > 0 else list(reversed(pts))                 # CCW: extrude goes +X
        s = extrude(Polygon(*pts, align=None), x1 - x0)
        return s.rotate(Axis((0, 0, 0), (1, 1, 1)), 120).moved(Location((x0, 0, 0)))

    def side_slot(x_wall, outward, y0, y1, zc):
        """45 deg slot through a side wall (x_wall inner face), falling towards the outside."""
        b = Box(6.0, y1 - y0, LOUVRE_T, align=(CEN, MIN_, CEN)).rotate(Axis.Y, 45 * outward)
        return b.moved(Location((x_wall + outward * WALL / 2, y0, zc)))

    def rear_slot(y_wall, x0, x1, zc):
        """45 deg slot through a wall facing +Y (y_wall inner face), falling towards the outside."""
        b = Box(x1 - x0, 6.0, LOUVRE_T, align=(MIN_, CEN, CEN)).rotate(Axis.X, -45)
        return b.moved(Location((x0, y_wall + WALL / 2, zc)))

    def seg(p, q, r):
        v = Vector(*q) - Vector(*p)
        return Cylinder(r, v.length, align=(CEN, CEN, MIN_)).moved(Location(Plane(origin=p, z_dir=v)))

    def capsule(points, r):
        s = [seg(points[i], points[i + 1], r) for i in range(len(points) - 1)]
        return reduce(lambda a, b: a + b, s)

    # ================================================================== case-front: the tilted shell (local frame)
    tray = block(-WALL, EW + WALL, -WALL, EH0 + WALL, 0, D) - block(0, EW, 0, EH0, WALL, D + 1)
    saddle_top = HZ - HDR_PLASTIC
    saddle_info = []
    for row, first, last in SADDLES:
        y = ROWS[row]
        xa, xb = pin_x(first) - SLOT_CLEAR, pin_x(last) + SLOT_CLEAR
        s = block(xa - CAP, xb + CAP, y - SADDLE_W / 2, y + SADDLE_W / 2, WALL - 0.01, saddle_top)
        s -= block(xa, xb, y - SLOT_W / 2, y + SLOT_W / 2, saddle_top - PIN_LONG - 1.5, saddle_top + 1)
        tray += s
        saddle_info.append({"row": row, "pins": [first, last], "x": [xa - CAP, xb + CAP], "y": y})
    FB_R = 2.9                                   # front-lid boss radius (half buried in the long walls)
    FB_Z0 = HZ + HT + 2.0                        # above the soldered pin tips
    FB_G = 2.3                                   # 45 deg gusset under each boss: reaches 2.3 mm down at the wall
    fboss = [(14.9, -0.6), (EW - 5.0, -0.6), (10.4, EH0 + 0.6), (EW - 5.0, EH0 + 0.6)]   # (x, yl): bottom-left in the J2 gap
    for bx, by in fboss:
        boss = zcyl(bx, by, FB_R, FB_Z0 - FB_G, D) & block(bx - 5, bx + 5, -WALL, EH0 + WALL, FB_Z0 - FB_G - 1, D + 1)
        if by < 0:       # wall at yl = 0, boss grows to +y
            cut = prism_yz([(0, FB_Z0 - FB_G), (3.0, FB_Z0 - FB_G + 3.0), (3.0, FB_Z0 - FB_G - 3), (0, FB_Z0 - FB_G - 3)],
                           bx - 5, bx + 5)
        else:            # wall at yl = EH0, boss grows to -y
            cut = prism_yz([(EH0, FB_Z0 - FB_G), (EH0 - 3.0, FB_Z0 - FB_G + 3.0), (EH0 - 3.0, FB_Z0 - FB_G - 3),
                            (EH0, FB_Z0 - FB_G - 3)], bx - 5, bx + 5)
        boss -= cut
        boss -= zcyl(bx, by, PILOT_D / 2, D - 6.0, D + 1)
        tray += boss
    # USB-C opening, 45 deg top corners (no 14 mm flat ceiling)
    uw, uh = USB_OPEN
    uy0, uy1, uz0, uz1, ch = USB_Y - uw / 2, USB_Y + uw / 2, USB_ZC - uh / 2, USB_ZC + uh / 2, 1.5
    tray -= prism_yz([(uy0, uz0), (uy1, uz0), (uy1, uz1 - ch), (uy1 - ch, uz1), (uy0 + ch, uz1), (uy0, uz1 - ch)],
                     -WALL - 1, 0.5)
    # left wall: BME wire hole (teardrop) + two screw clearance holes for the outrigger arms
    tray -= tear_x(-WALL - 1, 0.5, TUBE_L[0], TUBE_L[1], HOLE_TEAR_R)
    for ay, az in ARMS_L:
        tray -= xcyl(-WALL - 1, 0.5, ay, az, SCREW_CLEAR / 2)
    # floor: battery lead hole, screw holes to the base ribs
    tray -= zcyl(LEAD_X, LEAD_FLOOR_YL, LEAD_R, -1, WALL + 1)
    for rx in RIB_XS:
        tray -= zcyl(rx, RIB_YL, SCREW_CLEAR / 2, -1, WALL + 1)
    # sloping top wall: SMA, optional R-SMA knock-out (0.6 mm skin outside), GNSS cable hole (teardrops)
    tray -= tear_y(EH0 - 1, EH0 + WALL + 1, ANT_X, SMA_ZL, SMA_D / 2)
    tray -= tear_y(EH0 - 1, EH0 + WALL - WIFI_SKIN, ANT_X, RSMA_ZL, WIFI_HOLE_D / 2)
    tray -= tear_y(EH0 - 1, EH0 + WALL + 1, GNSS_CABLE[0], GNSS_CABLE[1], 2.0)
    # louvres in the right wall (low = inlet, high = outlet), 45 deg in the print orientation
    for zc in (9.0, 13.5, 18.0, 22.5):
        tray -= side_slot(EW, 1, 4.0, 24.0, zc)

    # ================================================================== front lid (local frame)
    def lid_plate(outline, ex0, ex1, ey0, ey1, notches):
        lid = rbox(outline, D, D + LID_T)
        lip = block(ex0 + LIP_GAP, ex1 - LIP_GAP, ey0 + LIP_GAP, ey1 - LIP_GAP, D - LIP_H, D + 0.01)
        lip -= block(ex0 + LIP_GAP + LIP_T, ex1 - LIP_GAP - LIP_T, ey0 + LIP_GAP + LIP_T, ey1 - LIP_GAP - LIP_T,
                     D - LIP_H - 1, D + 1)
        for nx, ny, nr in notches:
            lip -= zcyl(nx, ny, nr, D - LIP_H - 1, D + 1)
        return lid + lip

    e_out = (-WALL, EW + WALL, -WALL, EH0 + WALL)
    lid_f = lid_plate(e_out, 0, EW, 0, EH0, [(bx, by, FB_R + 0.4) for bx, by in fboss])
    for bx, by in fboss:
        lid_f -= zcyl(bx, by, SCREW_CLEAR / 2, D - 1, D + LID_T + 1)
    wcx, wcy, ww, wh = WINDOW
    wx, wy = BX0 + wcx, BY1 - wcy
    lid_f -= block(wx - ww / 2, wx + ww / 2, wy - wh / 2, wy + wh / 2, D - 1, D + LID_T + 1)
    c = WINDOW_CHAMFER
    chamfer = extrude(Rectangle(ww + 2 * c, wh + 2 * c), c + 0.01, dir=(0, 0, -1), taper=45)
    lid_f -= chamfer.moved(Location((wx, wy, D + LID_T + 0.01)))
    m, dpk = COVER_POCKET
    lid_f -= block(wx - ww / 2 - m, wx + ww / 2 + m, wy - wh / 2 - m, wy + wh / 2 + m, D - 1, D + dpk)
    sk_z0 = HZ + HT + OLED_H + SKIRT_GAP
    skirt = block(wx - ww / 2 - m - SKIRT_WALL, wx + ww / 2 + m + SKIRT_WALL,
                  wy - wh / 2 - m - SKIRT_WALL, wy + wh / 2 + m + SKIRT_WALL, sk_z0, D + 0.01)
    skirt -= block(wx - ww / 2 - m, wx + ww / 2 + m, wy - wh / 2 - m, wy + wh / 2 + m, sk_z0 - 1, D + dpk)
    lid_f += skirt
    for name in BUTTONS:
        bx, by = button_xy(name)
        lid_f += zcyl(bx, by, GUIDE_OD / 2, D - GUIDE_H, D + 0.01)
        lid_f -= zcyl(bx, by, PIN_HOLE / 2, D - GUIDE_H - 1, D + LID_T + 1)
    for row, first, last in SADDLES:
        y = ROWS[row]
        rib = block(pin_x(first) - 1.0, pin_x(last) + 1.0, y - 0.8, y + 0.8, HZ + HT + RIB_GAP, D + 0.01)
        for name in BUTTONS:
            rib -= zcyl(*button_xy(name), FOOT_D / 2 + 0.6, HZ, D + 1)
        lid_f += rib
    pusher = {n: zcyl(0, 0, FOOT_D / 2, 0, FOOT_H) + zcyl(0, 0, PIN_D / 2, 0, PIN_LEN[n]) for n in BUTTONS}
    pushers_local = {f"button-pin-{n.lower()}": pusher[n].moved(Location((*button_xy(n), FOOT_Z))) for n in BUTTONS}

    # ================================================================== case-base (desk frame, printed desk-down)
    bay_y1 = BAY_Y0 + BAY_D
    vault = ZT - WALL - BAY_Z1                                  # 45 deg chamfer height: flat ceiling = pocket - 2 * vault
    ceil_flat = BAY_D - 2 * vault
    outline = [RAMP0, (YB, 0.0), (YB, ZT), RAMP1]
    base = prism_yz(outline, -WALL, EW + WALL)
    pocket_pts = [(BAY_Y0, -1), (bay_y1, -1), (bay_y1, BAY_Z1), (bay_y1 - vault, BAY_Z1 + vault),
                  (BAY_Y0 + vault, BAY_Z1 + vault), (BAY_Y0, BAY_Z1)]
    base -= prism_yz(pocket_pts, 0, EW)
    base -= block(0, EW, Y_DESK - 2, BAY_Y0 - WALL, WALL, ZT + 1)                   # open void behind the shell floor
    base -= block(0, EW, RECESS_Y0, BAY_Y0 - WALL, -1, ZT + 1)
    base -= block(0, EW, bay_y1 + WALL, RECESS_Y1, -1, ZT - WALL)                   # rear compartment (ceiling = base top)
    base -= block(0, EW, RECESS_Y0, RECESS_Y1, -1, DOOR_T)                          # door recess in the floor
    rib_x = (18.0, EW / 2 + 1.0, EW - 18.0)
    for rx in rib_x:                                                                # crush ribs on the pocket long walls
        base += block(rx - RIB_W / 2, rx + RIB_W / 2, BAY_Y0 - 0.01, BAY_Y0 + RIB_PROTRUDE, DOOR_T + 0.6, BAY_Z1 + 0.01)
        base += block(rx - RIB_W / 2, rx + RIB_W / 2, bay_y1 - RIB_PROTRUDE, bay_y1 + 0.01, DOOR_T + 0.6, BAY_Z1 + 0.01)
    door_screws = [(x, y) for x in (8.0, EW - 8.0) for y in (BOSS_FY, BOSS_RY)]
    for x, y in door_screws:                                                        # door screw bosses beside the pocket walls
        wall_y = BAY_Y0 - WALL + 0.3 if y == BOSS_FY else bay_y1 + WALL - 0.3
        ya, yb2 = sorted((y, wall_y))
        bs = block(x - DOOR_BOSS_R, x + DOOR_BOSS_R, ya, yb2, DOOR_T, DOOR_T + DOOR_BOSS_H)
        bs += zcyl(x, y, DOOR_BOSS_R, DOOR_T, DOOR_T + DOOR_BOSS_H)
        bs -= zcyl(x, y, PILOT_D / 2, DOOR_T + 1.0, DOOR_T + DOOR_BOSS_H + 1)
        base += bs
    y_rib1 = BAY_Y0 - WALL + 0.01                                                   # triangular ribs under the shell floor
    for rx in RIB_XS:
        rib = prism_yz([(RAMP0[0] - 0.01, 0), (y_rib1, 0), (y_rib1, ramp_z(y_rib1))], rx - RIB_W_X / 2, rx + RIB_W_X / 2)
        rib -= block(rx - RIB_W_X, rx + RIB_W_X, RECESS_Y0, BAY_Y0, -1, DOOR_T)     # keep the door recess free
        base += rib
        base -= to_desk(zcyl(rx, RIB_YL, PILOT_D / 2, -RIB_PILOT, 0.05))             # pilot along the screw axis
    base -= tear_y(BAY_Y0 - WALL - 0.5, BAY_Y0 + 0.5, LEAD_X, LEAD_Z, LEAD_R)         # battery lead through the pocket front wall
    sw_y = BAY_Y0 + SWITCH_DY                                                        # power switch slot (left wall)
    base -= block(-WALL - 1, 0.5, sw_y - SWITCH_SLOT[0] / 2, sw_y + SWITCH_SLOT[0] / 2,
                  SWITCH_Z - SWITCH_SLOT[1] / 2, SWITCH_Z + SWITCH_SLOT[1] / 2)
    # top of the base: GNSS module posts, cap posts (pilots from above), alignment ridges
    gnss_bot = ZT + POST_H
    gy1 = GNSS_Y0 + GNSS_W
    cap_top = gnss_bot + GNSS_T + GNSS_LID_GAP + LID_T                               # top face of the cap
    cap_under = cap_top - LID_T
    for px in (GNSS_X0 + 3.0, GNSS_X0 + GNSS_L - 3.0):
        for py in (GNSS_Y0 + 3.0, gy1 - 3.0):
            base += zcyl(px, py, POST_R, ZT - 0.01, gnss_bot)
    lid_posts = [(32.0, 55.5), (EW - 5.5, 55.5), (32.0, 71.5), (EW - 5.5, 71.5)]
    for px, py in lid_posts:
        base += zcyl(px, py, 3.2, ZT - 0.01, cap_under - 0.05)
        base -= zcyl(px, py, PILOT_D / 2, cap_under - PILOT_DEPTH, cap_under)
    ridge_y = (CAP_Y0 + WALL + 1.0, YB - WALL - 1.0)
    for rx0 in (LIP_GAP, EW - LIP_GAP - LIP_T):
        base += block(rx0, rx0 + LIP_T, ridge_y[0], ridge_y[1], ZT - 0.01, ZT + LIP_H)

    # ================================================================== gnss-cap (desk frame, printed top face down)
    cap = block(-WALL, EW + WALL, CAP_Y0, YB, ZT, cap_top)
    cap -= block(0, EW, CAP_Y0 + WALL, YB - WALL, ZT - 1, cap_under)
    for px, py in lid_posts:
        cap -= zcyl(px, py, SCREW_CLEAR / 2, cap_under - 1, cap_top + 1)
    for px in (GNSS_X0 + 1.5, GNSS_X0 + GNSS_L - 3.5):                              # hold-down ribs on the module corners
        for py in (GNSS_Y0 + 1.5, gy1 - 3.5):
            cap += block(px, px + 2.0, py, py + 2.0, cap_under - GNSS_LID_GAP + 0.3, cap_under + 0.01)
    left_y0 = 58.5                                                                    # left louvres only behind the BME outrigger
    ch_y_max = CH_Y_CENTER + (CH_IW + 2 * WALL) / 2
    if left_y0 < ch_y_max + 2.0:
        raise ValueError("Left cap louvres reach the BME outrigger")
    for zc in (32.5, 37.0):
        cap -= side_slot(0.0, -1, left_y0, YB - WALL - 3.0, zc)
        cap -= side_slot(EW, 1, CAP_Y0 + WALL + 3.0, YB - WALL - 3.0, zc)
        cap -= rear_slot(YB - WALL, 6.0, 40.0, zc)
    cap -= tear_y(CAP_Y0 - 1, CAP_Y0 + WALL + 1, GNSS_CABLE[0], 31.8, 2.0, sign=-1)    # GNSS cable (apex down = up while printing)

    # ================================================================== bme-chamber + roof lid (chamber frame -> desk)
    # chamber frame: X lateral (desk +y), Y depth away from the shell (desk -x), front outer face at Y = 0
    cf_in = WALL
    y_b = cf_in + 7.5                                  # card front plane (air in front for the wires)
    cb_in = y_b + BME_CARD[1] + 6.5
    cb_out = cb_in + WALL
    chw = CH_IW + 2 * WALL
    tx = TUN_X_Y - CH_Y_CENTER                         # tube lateral position in the chamber frame
    arm_pos = []
    for ay, az in ARMS_L:
        _, ydesk, zdesk = dpt(0, ay, az)
        arm_pos.append((ydesk - CH_Y_CENTER, zdesk))
    chamber = rbox((-chw / 2, chw / 2, 0, cb_out), CH_FLOOR_Z, CH_TOP_IN)
    chamber -= block(-CH_IW / 2, CH_IW / 2, cf_in, cb_in, CH_FLOOR_Z + WALL, CH_TOP_IN + 1)
    rail_face = BME_CARD[0] / 2 - CARD_SLOT
    for side in (-1, 1):
        r0, r1 = sorted((side * rail_face, side * (CH_IW / 2 + 0.01)))
        rail = block(r0, r1, y_b - 1.0, y_b + BME_CARD[1] + 0.2, CH_FLOOR_Z + WALL - 0.01, CH_TOP_IN - LIP_H - 0.2)
        s0, s1 = sorted((side * rail_face, side * (BME_CARD[0] / 2 + 0.2)))
        rail -= block(s0, s1, y_b - 0.15, y_b + 1.75, BME_BOT, CH_TOP_IN + 1)      # slot for the PCB (1.6 mm)
        chamber += rail
    # three roof screws: the front-left corner stays free for the wire lane from the tube to the card
    ch_posts = [(sx * 9.9, py) for sx in (-1, 1) for py in (cf_in + 3.4, cb_in - 3.4) if (sx, py) != (-1, cf_in + 3.4)]
    for px, py in ch_posts:
        chamber += zcyl(px, py, CP_R, CH_FLOOR_Z + WALL - 0.01, CH_TOP_IN)
        chamber -= zcyl(px, py, PILOT_D / 2, CH_TOP_IN - 8.0, CH_TOP_IN + 1)
    wins = ((cf_in + 1.0, y_b - 1.2), (y_b + BME_CARD[1] + 0.4, cb_in - 1.0))
    louvre_z = [CH_FLOOR_Z + WALL + 3.0 + LOUVRE_PITCH * k for k in range(7)]
    louvre_z = [z for z in louvre_z if z + 2.3 < CH_TOP_IN - 1.0]
    for zc in louvre_z:
        for ya, yb_ in wins:
            for wx, out in ((-CH_IW / 2, -1), (CH_IW / 2, 1)):
                chamber -= side_slot(wx, out, ya, yb_, zc)
        chamber -= rear_slot(cb_in, -6.0, 6.0, zc)
    for dx in (-2.2, 2.2):                                                          # floor slots
        chamber -= block(dx - 1.0, dx + 1.0, cf_in + 2.0, cb_in - 2.0, CH_FLOOR_Z - 1, CH_FLOOR_Z + WALL + 0.5)
    # bridges across the 8 mm gap (Y from -GAP to 0): two arms with a 45 deg underside, the wire tube, a keel under the tube
    wire_outer = (WIRE_SLOT[0] + 2 * TUBE_WALL, WIRE_SLOT[1] + 2 * TUBE_WALL)
    arms = []
    for ax, az in arm_pos:
        a = prism_yz([(0.01, az + ARM_W / 2), (-GAP, az + ARM_W / 2), (-GAP, az - ARM_W / 2),
                      (0.01, az - ARM_W / 2 - GAP)], ax - ARM_W / 2, ax + ARM_W / 2)
        arms.append(a)
    tube = yslot(-GAP, 0.01, tx, TUN_Z, *wire_outer) - yslot(-GAP - 0.5, 0.02, tx, TUN_Z, *WIRE_SLOT)
    keel = block(tx - 1.5, tx + 1.5, -GAP + 1.0, 0.01, CH_FLOOR_Z, TUN_Z - wire_outer[1] / 2 + 0.01)
    bridges = arms + [tube, keel]
    for b in bridges:
        chamber += b
    chamber -= yslot(-0.5, cf_in + 0.5, tx, TUN_Z, *WIRE_SLOT)                      # wire slot through the front wall
    for ax, az in arm_pos:                                                           # arm pilots (screw from the shell side)
        chamber -= ycyl(-GAP - 0.5, cf_in - 1.0, ax, az, PILOT_D / 2)

    lid_b = rbox((-chw / 2, chw / 2, 0, cb_out), CH_TOP_IN, CH_TOP_IN + LID_T)
    lip = block(-CH_IW / 2 + LIP_GAP, CH_IW / 2 - LIP_GAP, cf_in + LIP_GAP, cb_in - LIP_GAP, CH_TOP_IN - LIP_H, CH_TOP_IN + 0.01)
    lip -= block(-CH_IW / 2 + LIP_GAP + LIP_T, CH_IW / 2 - LIP_GAP - LIP_T, cf_in + LIP_GAP + LIP_T,
                 cb_in - LIP_GAP - LIP_T, CH_TOP_IN - LIP_H - 1, CH_TOP_IN + 1)
    for px, py in ch_posts:
        lip -= zcyl(px, py, CP_R + 0.55, CH_TOP_IN - LIP_H - 1, CH_TOP_IN + 1)
    lid_b += lip
    for px, py in ch_posts:
        lid_b -= zcyl(px, py, SCREW_CLEAR / 2, CH_TOP_IN - 1, CH_TOP_IN + LID_T + 1)
    for sgn in (-1, 1):                                                              # two fingers on the card's top corners
        fx = sgn * 4.3
        lid_b += block(fx - 1.1, fx + 1.1, y_b - 0.5, y_b + 2.0, BME_TOP + 0.5, CH_TOP_IN + 0.01)

    def to_chamber(shape):
        return shape.rotate(Axis.Z, 90).moved(Location((CH_X_FRONT, CH_Y_CENTER, 0)))

    chamber_d, lid_b_d = to_chamber(chamber), to_chamber(lid_b)
    bridges_d = [to_chamber(b) for b in bridges]

    # ================================================================== battery door
    door = block(0.15, EW - 0.15, RECESS_Y0 + 0.2, RECESS_Y1 - 0.2, 0, DOOR_T)
    door = fillet(door.edges().filter_by(Axis.Z), 1.0)
    for x, y in door_screws:
        door -= zcyl(x, y, SCREW_CLEAR / 2, -1, DOOR_T + 1)
        door -= zcyl(x, y, HEAD_D / 2, -1, HEAD_H)
    pad_y = (BAY_Y0 + bay_y1) / 2
    for px in (20.0, EW - 20.0):
        for py in (pad_y - 7.5, pad_y + 7.5):
            door += block(px - PAD[0] / 2, px + PAD[0] / 2, py - PAD[1] / 2, py + PAD[1] / 2, DOOR_T - 0.01, DOOR_T + PAD[2])
    feet_x = (22.0, EW - 22.0)
    feet_y = (RECESS_Y0 + 6.0, RECESS_Y1 - 6.0)
    for x in feet_x:
        for y in feet_y:
            door -= zcyl(x, y, FOOT_DIA / 2, -1, FOOT_DEPTH)

    # ================================================================== envelopes (not printed)
    top = HZ + HT
    heltec = {"heltec-pcb": block(BX0, BX1, BY0, BY1, HZ, top)}
    heltec["oled"] = block(BX0 + 14.23, BX0 + 47.23, BY1 - 12.7 - 9, BY1 - 12.7 + 9, top, top + OLED_H)
    heltec["usb-c"] = block(BX0 - 0.8, BX0 + 6.8, USB_Y - 4.5, USB_Y + 4.5, top, top + 3.3)
    heltec["wifi-spring"] = zcyl(BX0 + 10, BY1 - 5, 1.8, top, top + 5.5)
    heltec["ipex"] = block(BX1 - 5.0, BX1 - 1.0, USB_Y - 2, USB_Y + 2, top, top + 2.5)   # TODO position
    heltec["battery-conn"] = block(BX0 + 0.5, BX0 + 7.0, USB_Y - 3.5, USB_Y + 3.5, HZ - 3.5, HZ)  # TODO SH1.25 pos
    for name in BUTTONS:
        bx, by = button_xy(name)
        heltec[f"switch-{name}"] = block(bx - 2, bx + 2, by - 1.75, by + 1.75, top, top + BTN_H)
    for row, y in ROWS.items():
        heltec[f"header-{row}"] = block(pin_x(1) - 1.27, pin_x(18) + 1.27, y - 1.27, y + 1.27, HZ - HDR_PLASTIC, HZ)
        for n in range(1, 19):
            x = pin_x(n)
            heltec[f"pintip-{row}-{n}"] = block(x - 0.5, x + 0.5, y - 0.5, y + 0.5, top, top + 1.5)
            if (row, n) in WIRED:
                heltec[f"dupont-{row}-{n}"] = block(x - 1.27, x + 1.27, y - 1.27, y + 1.27,
                                                    HZ - HDR_PLASTIC - DUPONT, HZ - HDR_PLASTIC)
            else:
                heltec[f"pin-{row}-{n}"] = block(x - 0.32, x + 0.32, y - 0.32, y + 0.32,
                                                 HZ - HDR_PLASTIC - PIN_LONG, HZ - HDR_PLASTIC)
    # screw heads (inside the shell) and bulkhead nuts
    for ay, az in ARMS_L:
        heltec[f"screw-arm-{ay:g}-{az:g}"] = xcyl(0.0, HEAD_H, ay, az, HEAD_D / 2 + 0.3)
    for rx in RIB_XS:
        heltec[f"screw-rib-{rx:g}"] = zcyl(rx, RIB_YL, HEAD_D / 2 + 0.3, WALL, WALL + HEAD_H)
    heltec["sma-nut"] = ycyl(EH0 - 4.0, EH0, ANT_X, SMA_ZL, SMA_NUT / 2)
    heltec["rsma-nut"] = ycyl(EH0 - 4.0, EH0, ANT_X, RSMA_ZL, WIFI_NUT / 2)
    plug_l = block(-WALL - 25, BX0 - 0.8 - 0.4, USB_Y - 6.1, USB_Y + 6.1, USB_ZC - 3.5, USB_ZC + 3.5)
    gnss = {"gnss-pcb": block(GNSS_X0, GNSS_X0 + GNSS_L, GNSS_Y0, gy1, gnss_bot, gnss_bot + 1.6),
            "gnss-patch": block(GNSS_X0 + 3, GNSS_X0 + GNSS_L - 3, GNSS_Y0 + 3, gy1 - 3, gnss_bot + 1.6,
                                cap_under - GNSS_LID_GAP)}
    # BME card envelope 13.5 x 3.5 x 16.5 in the chamber frame: PCB 1.6 mm full width, components in the middle 10 mm
    bme = {"bme-card": block(-BME_CARD[0] / 2, BME_CARD[0] / 2, y_b, y_b + 1.6, BME_BOT, BME_TOP),
           "bme-components": block(-5.0, 5.0, y_b + 1.6, y_b + BME_CARD[1], BME_BOT, BME_TOP),
           "bme-wires-riser": block(-2.2, 2.2, y_b - 3.0, y_b + 0.2, TUN_Z - 1.0, BME_BOT + 0.2),
           "bme-wires": block(tx - 2.2, 2.2, y_b - 3.0, y_b - 1.2, TUN_Z - 1.0, TUN_Z + 1.0)}
    bme = {k: to_chamber(v) for k, v in bme.items()}
    holder_y0 = BAY_Y0 + RIB_PROTRUDE
    cell = {"cell-holder": block(HOLDER_X0, HOLDER_X0 + HOLDER[0], holder_y0, bay_y1 - RIB_PROTRUDE,
                                 DOOR_T + PAD[2], BAY_Z1),
            "switch": block(0, SWITCH_BODY[0], sw_y - SWITCH_BODY[1] / 2, sw_y + SWITCH_BODY[1] / 2,
                            SWITCH_Z - SWITCH_BODY[2] / 2, SWITCH_Z + SWITCH_BODY[2] / 2)}

    # ================================================================== checks
    tray_d, lid_f_d = to_desk(tray), to_desk(lid_f)
    pushers = {k: to_desk(v) for k, v in pushers_local.items()}
    parts = {"case-front": tray_d, "lid-front": lid_f_d, "case-base": base, "battery-door": door, "gnss-cap": cap,
             "bme-chamber": chamber_d, "lid-bme": lid_b_d, **pushers}
    for name, shape in parts.items():
        if not shape.is_valid or len(shape.solids()) != 1:
            raise ValueError(f"{name}: invalid or disconnected solid ({len(shape.solids())} solids)")

    def box_of(shape):
        b = shape.bounding_box()
        return (b.min.X, b.min.Y, b.min.Z, b.max.X, b.max.Y, b.max.Z)

    def boxes_touch(a, b, tol=0.001):
        return all(a[i] < b[i + 3] - tol and b[i] < a[i + 3] - tol for i in range(3))

    names = list(parts)
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            if not boxes_touch(box_of(parts[a]), box_of(parts[b])):
                continue
            inter = parts[a] & parts[b]
            if inter.volume > 0.001:
                bb = inter.bounding_box()
                raise ValueError(f"Collision {a}/{b}: {inter.volume:.3f} mm3 at {bb.min} .. {bb.max}")

    def check_env(env_name, env, targets):
        eb = box_of(env)
        for tname in targets:
            if not boxes_touch(eb, box_of(parts[tname])):
                continue
            inter = parts[tname] & env
            if inter.volume > 0.001:
                _b = inter.bounding_box()
                raise ValueError(f"{tname} collides with envelope {env_name} at {_b.min} .. {_b.max}")

    for env_name, env in heltec.items():
        check_env(env_name, to_desk(env), ("case-front", "lid-front", "case-base", "gnss-cap", "bme-chamber"))
    check_env("usb-plug", to_desk(plug_l), tuple(parts))
    for env_name, env in {**gnss, **bme, **cell}.items():
        check_env(env_name, env, tuple(n for n in parts if not n.startswith("button")))
    cell_env = zcyl(0, 0, 9.4, 0, 70.0).rotate(Axis.Y, 90).moved(
        Location((HOLDER_X0 + 4.0, (BAY_Y0 + bay_y1) / 2, 12.5)))          # protected 18650, dia 18.8 x 70
    for name in ("case-base", "battery-door"):
        if (cell_env & parts[name]).volume > 0.001:
            raise ValueError(f"18650 envelope collides with {name}")

    # wire paths through the real holes: BME wires (shell -> tube -> card), battery lead (pocket -> shell floor)
    card_front = (CH_X_FRONT - (y_b - 1.5), CH_Y_CENTER, BME_BOT)
    to_card = [(CH_X_FRONT - WALL, TUN_X_Y, TUN_Z), (CH_X_FRONT - (y_b - 1.5), CH_Y_CENTER - 1.0, TUN_Z + 1.0), card_front]
    wires = {}
    for label, row, n in (("J3-1 GND", "J3", 1), ("J3-2 3V3", "J3", 2), ("J2-13 SDA", "J2", 13), ("J2-14 SCL", "J2", 14)):
        x, y = pin_x(n), ROWS[row]
        zl0 = HZ - HDR_PLASTIC - DUPONT                                       # bottom of the Dupont housing
        local = [(x, y, zl0), (x, y + (6.0 if row == "J2" else -6.0), 5.0), (3.0, TUBE_L[0] + 1.0, 6.0),
                 (-0.5, TUBE_L[0], TUBE_L[1])]
        pts = [dpt(*p) for p in local] + to_card
        ln = sum(math.dist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        wires[label] = (pts, ln)
        tube_only = capsule(pts[:5], 0.9)                                    # wire bundle: inside the shell and through the wall hole
        for tname in ("case-front", "case-base", "bme-chamber"):
            if (tube_only & parts[tname]).volume > 0.001:
                raise ValueError(f"BME wire {label} is obstructed by {tname}")
    wire_len = {k: round(v[1], 1) for k, v in wires.items()}
    lead_pts = [(LEAD_X, BAY_Y0 + 0.5, LEAD_Z), dpt(LEAD_X, LEAD_FLOOR_YL, 0.0), dpt(LEAD_X, LEAD_FLOOR_YL, 19.0)]
    lead_cap = capsule(lead_pts, 1.5)
    for tname in ("case-front", "case-base"):
        if (lead_cap & parts[tname]).volume > 0.001:
            raise ValueError(f"Battery lead path is obstructed by {tname}")
    lead_len = round(sum(math.dist(lead_pts[i], lead_pts[i + 1]) for i in range(2)), 1)
    for row, n in WIRED:
        if heltec[f"dupont-{row}-{n}"].bounding_box().min.Z - WALL < BEND - 0.01:
            raise ValueError("No bend room below the Dupont housings")
    for row, first, last in SADDLES:
        for k in range(first, last + 1):
            if (to_desk(heltec[f"pin-{row}-{k}"]) & parts["case-front"]).volume > 0.001:
                raise ValueError(f"Pin {row}.{k} hits a saddle")
    if abs(skirt.bounding_box().min.Z - sk_z0) > 0.01:
        raise ValueError("Display skirt height")

    iso = {}
    gap_region = block(CH_X_FRONT + 0.01, -WALL - 0.01, CH_Y_CENTER - chw / 2 - 6, CH_Y_CENTER + chw / 2 + 6, 0, H + 40)
    expected = sum((gap_region & b).volume for b in bridges_d)
    in_gap_other = sum((gap_region & p).volume for n_, p in parts.items() if n_ != "bme-chamber")
    in_gap_ch = (gap_region & chamber_d).volume
    if in_gap_other > 0.01:
        raise ValueError(f"Air gap obstructed by the case: {in_gap_other:.2f} mm3")
    if in_gap_ch > expected * 1.03:
        raise ValueError(f"Air gap obstructed: {in_gap_ch:.1f} mm3 vs arms+tube+keel {expected:.1f}")
    iso.update(material_in_air_gap_mm3=round(in_gap_ch, 1), arms_plus_tube_plus_keel_mm3=round(expected, 1),
               bridges="2 arms + wire tube (+ 3 mm keel rib under the tube)", air_gap_mm=GAP)
    roof = block(CH_X_FRONT - cb_out, CH_X_FRONT, CH_Y_CENTER - chw / 2, CH_Y_CENTER + chw / 2, CH_TOP_IN, CH_TOP_IN + LID_T)
    holes = sum(zcyl(px, py, SCREW_CLEAR / 2, CH_TOP_IN, CH_TOP_IN + LID_T).volume for px, py in ch_posts)
    missing = roof.volume - (roof & lid_b_d).volume
    if missing > holes + 90.0:
        raise ValueError("BME roof is not closed")
    iso["roof_closed_missing_mm3"] = round(missing, 1)
    chamber_min_z = chamber_d.bounding_box().min.Z
    if chamber_min_z < 10.0 - 0.01:
        raise ValueError(f"BME chamber floor below 10 mm ({chamber_min_z:.2f})")
    iso["chamber_floor_above_desk_mm"] = round(chamber_min_z, 2)
    iso["card_air_mm"] = {"front": round(y_b - cf_in, 1), "back": round(cb_in - y_b - BME_CARD[1], 1),
                          "sides": round((CH_IW - BME_CARD[0]) / 2, 1), "below": round(BME_BOT - CH_FLOOR_Z - WALL, 1),
                          "above": round(CH_TOP_IN - BME_TOP, 1)}
    iso["chamber_y_range"] = [round(CH_Y_CENTER - chw / 2, 1), round(CH_Y_CENTER + chw / 2, 1)]
    iso["no_vent_towards_chamber"] = "left-wall louvres of the cap start at y %.1f (chamber ends at %.1f)" % (left_y0, ch_y_max)

    walls = {"hull_and_shell_walls": WALL, "lid_plate": LID_T, "lip": LIP_T, "wire_tube_wall": TUBE_WALL,
             "door_foot_remaining": DOOR_T - FOOT_DEPTH, "door_boss_wall_around_pilot": DOOR_BOSS_R - PILOT_D / 2,
             "front_boss_wall_around_pilot": FB_R - PILOT_D / 2, "bme_post_wall_around_pilot": CP_R - PILOT_D / 2,
             "gnss_lid_post_wall": 3.2 - PILOT_D / 2, "rib_wall_around_pilot": RIB_W_X / 2 - PILOT_D / 2,
             "bme_arm_wall_around_pilot": ARM_W / 2 - PILOT_D / 2,
             "vault_ceiling_plate": ZT - (BAY_Z1 + vault)}
    walls_ok = {k: v >= MIN_WALL - 1e-6 for k, v in walls.items()}
    if not all(walls_ok.values()):
        raise ValueError(f"Wall below {MIN_WALL} mm: {walls_ok}")

    def wall_thickness(mesh, samples=5000, seed=1, pitch=0.3):
        """Rough local wall thickness (+-pitch) by marching along the inward normal through a voxel copy.
        Sharp louvre / chamfer edges read as thin: informational only."""
        occ = mesh.voxelized(pitch).fill()
        mat = occ.matrix
        pts, fid = trimesh.sample.sample_surface(mesh, samples, seed=seed)
        nrm = mesh.face_normals[fid]
        dist = np.full(len(pts), 6.0)
        alive = np.ones(len(pts), bool)
        for t in np.arange(0.15, 6.0, 0.1):
            idx = occ.points_to_indices(pts - nrm * t)
            inside = np.zeros(len(pts), bool)
            okb = ((idx >= 0) & (idx < np.array(mat.shape))).all(axis=1)
            inside[okb] = mat[tuple(idx[okb].T)]
            gone = alive & ~inside
            dist[gone] = t
            alive &= inside
        return {"p5_mm": round(float(np.percentile(dist, 5)), 2), "median_mm": round(float(np.median(dist)), 2),
                "fraction_below_1p5": round(float((dist < 1.5).mean()), 4)}

    def overhang(mesh):
        """Down-facing faces steeper than 45 deg (normal z < -0.75, not on the bed), grouped into connected regions.
        A region whose short side is <= BRIDGE_MAX counts as a bridge / small hole (prints without support);
        everything else is 'critical' (needs support or a design change)."""
        nz, ctr, area = mesh.face_normals[:, 2], mesh.triangles_center, mesh.area_faces
        cand = (nz < -0.75) & (ctr[:, 2] > 0.05)
        idx = np.where(cand)[0]
        total = float(area[idx].sum())
        if len(idx) == 0:
            return {"total_mm2": 0.0, "bridged_mm2": 0.0, "critical_mm2": 0.0, "critical_regions": []}
        adj = mesh.face_adjacency
        keep = cand[adj[:, 0]] & cand[adj[:, 1]]
        comps = trimesh.graph.connected_components(adj[keep], nodes=idx, min_len=1)
        bridged, critical, regions = 0.0, 0.0, []
        for comp in comps:
            comp = np.asarray(comp)
            verts = mesh.vertices[np.unique(mesh.faces[comp])]
            ext = verts.max(0) - verts.min(0)
            short = float(min(ext[0], ext[1]))
            a = float(area[comp].sum())
            if short <= BRIDGE_MAX:
                bridged += a
            else:
                critical += a
                regions.append({"area_mm2": round(a, 1), "extent_xy_mm": [round(float(ext[0]), 1), round(float(ext[1]), 1)],
                                "z_mm": round(float(verts[:, 2].min()), 1)})
        regions.sort(key=lambda r: -r["area_mm2"])
        return {"total_mm2": round(total, 1), "bridged_mm2": round(bridged, 1), "critical_mm2": round(critical, 1),
                "critical_regions": regions[:6]}

    # ================================================================== export (print orientation)
    def to_floor(shape, axis_rot=None):
        s = shape.rotate(*axis_rot) if axis_rot else shape
        return s.moved(Location((0, 0, -s.bounding_box().min.Z)))

    flip_local = lambda s: s.rotate(Axis.X, 180).moved(Location((0, 0, D + LID_T)))
    printable = {"case-front": to_floor(tray),                            # back wall down, as modelled in the local frame
                 "lid-front": flip_local(lid_f),
                 "case-base": to_floor(base),
                 "battery-door": door,
                 "gnss-cap": to_floor(cap, (Axis.X, 180)),
                 "bme-chamber": to_floor(chamber),
                 "lid-bme": to_floor(lid_b, (Axis.X, 180)),
                 **{k: pusher[n] for k, n in zip(pushers_local, BUTTONS)}}
    orientation = {"case-front": "back wall (floor of the shell) down, open face up", "lid-front": "outside up (flipped)",
                   "case-base": "desk-down (as on the desk)", "battery-door": "flat", "gnss-cap": "top face down (flipped)",
                   "bme-chamber": "floor down, front (gap side) wall vertical", "lid-bme": "outside down (flipped)",
                   "button-pin-prg": "upright", "button-pin-rst": "upright"}
    output.mkdir(parents=True, exist_ok=True)
    for old in output.glob(f"{STEM}-*"):                                   # drop exports of parts that no longer exist
        part = old.name[len(STEM) + 1:].rsplit(".", 1)[0]
        if part != "assembly" and part not in PARTS_NOW:
            old.unlink()
            print("removed", old.name)
    report = {"revision": 3, "frame": "X right (USB-C on the left), Y away from the user, Z up; desk = Z 0",
              "cells": CELLS, "tilt_deg": TILT,
              "wedge": {"height": round(H, 2), "slope_bottom_z": round(ZS, 2), "slope_top_y": round(YT, 2),
                        "desk_contact_from_y": round(Y_DESK, 2), "base_rear_y": round(YB, 2),
                        "base_top_z": round(ZT, 2), "ramp_top_y": round(YR, 2), "cap_top_z": round(cap_top, 2)},
              "heltec_chamber_inner_mm": [EW, EH0, D - WALL], "chamber_perp_depth_incl_lid": LOCAL_D,
              "shell_to_base": {"screws": "3 x M2.5 x 10 self-tapping, from inside the shell (Heltec out) through the floor into triangular ribs",
                                "rib_x": list(RIB_XS), "screw_line_local_y": RIB_YL, "pilot_depth_mm": RIB_PILOT,
                                "ramp_gap_mm": RAMP_GAP},
              "battery_bay": {"pocket_inner_xyz": [EW, BAY_D, BAY_Z1 - DOOR_T], "holder_incl_tolerance": list(HOLDER),
                              "crush_ribs": "3 per long wall, 0.6 mm each", "door_pads_mm": PAD[2],
                              "door_thickness": DOOR_T, "ceiling": "45 deg vault from z %.1f, flat part %.1f mm wide at z %.2f"
                                                                    % (BAY_Z1, ceil_flat, BAY_Z1 + vault),
                              "lead_path_mm": lead_len},
              "gnss_bay": {"module_mm": [GNSS_L, GNSS_W, GNSS_T], "x0": GNSS_X0, "y0": GNSS_Y0,
                           "estimated": "module size is a placeholder (TODO); cable hole position TODO (V4 GNSS connector unknown)"},
              "antennas": {"sma_868_in_top_wall": {"x": ANT_X, "local_z": SMA_ZL}, "rsma_knockout": {"x": ANT_X, "local_z": RSMA_ZL},
                           "note": "bulkheads sit in the sloping top wall of the shell; the antennas lean 30 deg back; u.FL positions TODO"},
              "bme_outrigger": {"card_mm": list(BME_CARD), "side": "left of the shell (x < 0), 8 mm air gap",
                                "chamber_outer_x": [round(CH_X_FRONT - cb_out, 1), round(CH_X_FRONT, 1)],
                                "chamber_y": iso["chamber_y_range"],
                                "chamber_z": [round(CH_FLOOR_Z, 2), round(CH_TOP_IN + LID_T, 2)],
                                "card_wire_edge": "bottom (TODO verify the header edge of the real module)",
                                "wire_tube": {"y": round(TUN_X_Y, 2), "z": round(TUN_Z, 2), "slot": list(WIRE_SLOT)},
                                "wire_length_mm_shell_pin_to_card_edge": wire_len,
                                "screws": "2 x M2.5 x 12 from inside the shell through the left wall into the arms",
                                "seal": "stuff the wire tube with foam / hot glue after wiring"},
              "isolation": iso, "min_wall_design_rule_mm": MIN_WALL, "walls_mm": {k: round(v, 2) for k, v in walls.items()},
              "saddles": saddle_info, "usb_opening_yz": list(USB_OPEN),
              "switch": {"y": sw_y, "z": SWITCH_Z, "slot": list(SWITCH_SLOT)},
              "button_pin_length_mm": {n: round(v, 2) for n, v in PIN_LEN.items()},
              "overhang_rule": "down-facing faces steeper than 45 deg (normal z < -0.75) in the export orientation; regions with a short side <= %g mm count as bridges / small holes" % BRIDGE_MAX,
              "parts": {}, "wall_thickness_ray_samples": {},
              "qualification": "CAD checks only; Heltec / BME / GNSS / holder sizes and positions are estimates, not measured"}
    for name, shape in printable.items():
        if not shape.is_valid or len(shape.solids()) != 1:
            raise ValueError(f"Invalid printable {name}")
        stem = output / f"{STEM}-{name}"
        export_step(shape, str(stem) + ".step")
        export_stl(shape, str(stem) + ".stl", tolerance=0.03, angular_tolerance=0.15)
        mesh = trimesh.load_mesh(str(stem) + ".stl")
        if not mesh.is_watertight or not mesh.is_volume or len(mesh.split()) != 1:
            raise ValueError(f"{name}: exported mesh is not a single closed volume")
        if abs(mesh.volume - shape.volume) / shape.volume > 0.005:
            raise ValueError(f"{name}: STL/CAD volume mismatch")
        if abs(mesh.bounds[0, 2]) > 0.001:
            raise ValueError(f"{name}: print does not start at Z=0")
        oh = overhang(mesh)
        report["parts"][name] = {"size_mm": [round(v, 2) for v in mesh.extents.tolist()],
                                 "volume_mm3": round(shape.volume, 1), "watertight": True, "single_solid": True,
                                 "print_orientation": orientation[name], "overhang_over_45deg": oh,
                                 "overhang_area_over_45deg_mm2": oh["total_mm2"]}
        if not name.startswith("button"):
            report["wall_thickness_ray_samples"][name] = wall_thickness(mesh)
        print(f"PASS {name}: {mesh.extents.round(2)}, overhang>45deg total {oh['total_mm2']}, bridged/small {oh['bridged_mm2']}, "
              f"critical {oh['critical_mm2']} {oh['critical_regions'][:3]}")
    report["critical_overhang_total_mm2"] = round(sum(p["overhang_over_45deg"]["critical_mm2"] for p in report["parts"].values()), 1)
    overall = Compound([tray_d, lid_f_d, base, cap, chamber_d, lid_b_d, door]).bounding_box()
    report["overall_mm"] = [round(overall.size.X, 1), round(overall.size.Y, 1), round(overall.size.Z, 1)]
    print("overall W x D x H:", report["overall_mm"], "wire lengths:", wire_len)
    heltec_d = {k: to_desk(v) for k, v in heltec.items()}
    export_step(Compound([tray_d, lid_f_d, base, cap, chamber_d, lid_b_d, door, *pushers.values(), *heltec_d.values(),
                          *bme.values(), *gnss.values(), *cell.values(), cell_env]),
                str(output / f"{STEM}-assembly.step"))
    (output / "validation.json").write_text(json.dumps(report, indent=2) + "\n")

    # ================================================================== preview
    inner = [(heltec_d["heltec-pcb"], "#2f7a4a"), (heltec_d["oled"], "#1d1d1d"), (heltec_d["usb-c"], "#b9b9b9"),
             (heltec_d["header-J3"], "#2a2a2a"), (heltec_d["header-J2"], "#2a2a2a")]
    inner += [(heltec_d[f"dupont-{r}-{n}"], "#1d1d1d") for r, n in WIRED]
    inner += [(heltec_d[k], "#c8a24a") for k in heltec_d if k.startswith("pin-")]
    inner += [(gnss["gnss-pcb"], "#2f7a4a"), (gnss["gnss-patch"], "#c9c9a8")]
    inner += [(bme["bme-card"], "#7b46a8"), (bme["bme-components"], "#5a3480"), (bme["bme-wires"], "#1d1d1d"),
              (bme["bme-wires-riser"], "#1d1d1d")]
    inner += [(cell["cell-holder"], "#d08a3c"), (cell_env, "#3b7dd8"), (cell["switch"], "#cc3333")]
    antenna = [to_desk(ycyl(EH0 + WALL, EH0 + WALL + 90.0, ANT_X, SMA_ZL, 4.5))]
    preview(output, parts, printable, inner, antenna, (20.0, TUN_X_Y))


def preview(output, parts, printable, inner, antenna, sections):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from build123d import Align, Axis, Box, Location

    def up(shape):          # desk Z-up frame -> the Y-up frame of case_minimal.render (user side towards the viewer)
        return shape.rotate(Axis.X, -90)

    col = {"case-front": "#5d8aa0", "case-base": "#4a7388", "lid-front": "#a9c4d0", "gnss-cap": "#a9c4d0",
           "bme-chamber": "#6f9bb0", "lid-bme": "#a9c4d0", "battery-door": "#8fb0c0"}
    pins = [p for k, p in parts.items() if k.startswith("button")]
    solid = [(parts[k], c) for k, c in col.items()]
    closed = solid + [(p, "#22323a") for p in pins] + [(a, "#3a3a3a") for a in antenna]
    opened = [(parts["case-front"], col["case-front"]), (parts["case-base"], col["case-base"]),
              (parts["bme-chamber"], col["bme-chamber"])] + inner

    def moved(name, dx, dy, dz):
        return parts[name].moved(Location((dx, dy, dz)))

    # face normal in the desk frame is (0, -0.866, 0.5): the front lid moves 38 mm along it
    lid_dy, lid_dz = -0.866 * 38.0, 0.5 * 38.0
    exploded = [(moved("case-base", 0, 8, 0), col["case-base"]),
                (moved("case-front", 0, -14, 14), col["case-front"]),
                (moved("lid-front", 0, -14 + lid_dy, 14 + lid_dz), col["lid-front"]),
                (moved("gnss-cap", 0, 8, 44), col["gnss-cap"]),
                (moved("battery-door", 0, 8, -30), col["battery-door"]),
                (moved("bme-chamber", -34, 0, 0), col["bme-chamber"]),
                (moved("lid-bme", -34, 0, 40), col["lid-bme"])]
    exploded += [(moved(k, 0, -14 + lid_dy, 14 + lid_dz), "#22323a") for k in parts if k.startswith("button")]
    # every printable part in its print orientation, laid out side by side (desk-like frame, Z up)
    order = ["case-base", "case-front", "gnss-cap", "bme-chamber", "lid-front", "lid-bme", "battery-door",
             "button-pin-prg", "button-pin-rst"]
    flat, x_cursor = [], 0.0
    row_y = 0.0
    for k in order:
        s = printable[k]
        bb = s.bounding_box()
        if x_cursor > 230:
            x_cursor, row_y = 0.0, row_y + 120.0
        flat.append((s.moved(Location((x_cursor - bb.min.X, row_y - bb.min.Y, 0))), col.get(k, "#22323a")))
        x_cursor += bb.size.X + 10.0
    views = [("Closed, on the desk (antenna illustrative)", closed, (-0.55, 0.42, 0.85)),
             ("Closed, from the rear left: BME280 outrigger beside the shell, 8 mm gap", closed, (-0.75, 0.45, -0.6)),
             ("Exploded view", exploded, (-0.62, 0.45, 0.75)),
             ("Shell + base + outrigger with lids / cap / door removed (Heltec V4, GNSS, BME280, 18650)", opened, (-0.55, 0.55, 0.85)),
             ("All parts in print orientation (cap / lids flipped, shell on its back wall)", flat, (-0.25, 0.95, 0.35))]
    keep_parts = [(k, col[k]) for k in col]
    sx, sy = sections
    keep = Box(400, 400, 400, align=(Align.MAX, Align.CENTER, Align.CENTER)).moved(Location((sx, 0, 0)))
    sec = [(parts[k] & keep, c) for k, c in keep_parts] + [(s & keep, c) for s, c in inner]
    views.append((f"Section X = {sx:g} mm", [(s, c) for s, c in sec if s.volume > 0.01], (0.93, 0.18, 0.32)))
    keep_y = Box(400, 400, 400, align=(Align.CENTER, Align.MAX, Align.CENTER)).moved(Location((0, sy, 0)))
    sec = [(parts[k] & keep_y, c) for k, c in keep_parts] + [(s & keep_y, c) for s, c in inner]
    views.append((f"Section Y = {sy:.1f} mm (wire tube), seen from behind", [(s, c) for s, c in sec if s.volume > 0.01],
                  (-0.35, 0.25, -0.9)))
    fig, axes = plt.subplots(2, 4, figsize=(28, 12))
    for ax in axes.ravel():
        ax.set_axis_off()
    for ax, (title, items, camera) in zip(axes.ravel(), views):
        ax.imshow(render([(up(s), c) for s, c in items], camera, size=(900, 700)))
        ax.set_title(title, fontsize=10)
    fig.suptitle("Universal Weather Node - minimal desktop case, rev 3: tilted Heltec shell + base + GNSS cap + "
                 "BME280 outrigger, every part prints flat (no supports planned)", fontsize=12)
    fig.subplots_adjust(left=0.01, right=0.99, bottom=0.01, top=0.94, wspace=0.03, hspace=0.07)
    fig.savefig(output / "preview.png", dpi=100)
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=OUT)
    parser.add_argument("--cells", type=int, choices=(1, 2), default=1)
    args = parser.parse_args()
    generate(args.output, args.cells)
