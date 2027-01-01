"""V4 Light Rev 1.1: adds J10, an optional Qwiic / STEMMA QT socket (JST SH 4-pin, vertical,
BM04B-SRSS-TB) behind the I2C screw terminal J8, in parallel on the same nets
(SDA_EXT / SCL_EXT behind D19 and R16 / R17, +3V3 behind F1), so J8, J10 or both can be
fitted. Moves D19 up 2.2 mm to make room, re-routes only that corner, moves the J8 texts,
sets the revision text to Rev 1.1 and refills the pours. Run once on the Rev 1.0 board with
KiCad's Python:
  python3 tools/pcbgen/qwiic_light.py pcb/v4-light/universal-weather-node-v4-light.kicad_pcb <J10 symbol uuid>
Qwiic pin order: 1 GND, 2 3V3, 3 SDA, 4 SCL.
"""
import sys
import pcbnew

PCB, SYM_UUID = sys.argv[1], sys.argv[2]
FPDIR = "/Applications/KiCad/KiCad.app/Contents/SharedSupport/footprints"
b = pcbnew.LoadBoard(PCB)
mm, V = pcbnew.FromMM, lambda x, y: pcbnew.VECTOR2I(pcbnew.FromMM(x), pcbnew.FromMM(y))
net = lambda n: b.FindNet(n)
F, B = pcbnew.F_Cu, pcbnew.B_Cu
FPS = {fp.GetReference(): fp for fp in b.GetFootprints()}
assert "J10" not in FPS, "J10 already on the board"
DY = -2.2                                    # D19 moves up by 2.2 mm
J10_X, J10_Y = 106.4, 117.75                 # pads 1..4 at x 104.9 .. 107.9, y 119.075 (courtyard clear of R16 and D13)


def near(p, x, y, tol=0.03):
    return abs(pcbnew.ToMM(p.x) - x) < tol and abs(pcbnew.ToMM(p.y) - y) < tol


def seg_is(t, x1, y1, x2, y2):
    s, e = t.GetStart(), t.GetEnd()
    return (near(s, x1, y1) and near(e, x2, y2)) or (near(s, x2, y2) and near(e, x1, y1))


# ---- copper around D19 that no longer fits ----
REMOVE_SEGS = {
    "/SDA_EXT": [(100.84, 116.06, 104.44, 116.06), (104.44, 116.06, 104.59, 116.21)],
    "/SCL_EXT": [(107.5, 117.22, 106.5, 116.21), (107.5, 119.56, 107.5, 117.22), (107.5, 125.0, 107.5, 119.56),
                 (107.5, 119.56, 114.84, 119.56)],
    "GND": [(109.59, 114.02, 105.87, 114.02), (105.87, 114.02, 105.55, 114.34), (105.55, 114.34, 105.55, 113.04),
            (105.55, 109.05, 105.55, 113.04), (104.89, 108.39, 105.55, 109.05)],   # C8.2 keeps its pour connection
}
removed = 0
for t in list(b.GetTracks()):
    n = t.GetNetname()
    if t.GetClass() == "PCB_VIA":
        if n == "GND" and near(t.GetPosition(), 105.55, 113.04):
            b.Delete(t); removed += 1
    elif any(seg_is(t, *s) for s in REMOVE_SEGS.get(n, [])):
        b.Delete(t); removed += 1
assert removed == 12, f"expected 12 tracks / vias to remove, found {removed} (board not Rev 1.0?)"

# ---- D19 up, its "opt." note with it ----
d19 = FPS["D19"]
p = d19.GetPosition(); d19.SetPosition(pcbnew.VECTOR2I(p.x, p.y + mm(DY)))
for d in b.GetDrawings():
    if d.GetClass() == "PCB_TEXT" and d.GetText() == "opt." and near(d.GetPosition(), 103.15, 115.28, 0.1):
        q = d.GetPosition(); d.SetPosition(pcbnew.VECTOR2I(q.x, q.y + mm(DY + 0.65)))   # below R16's reference

# ---- J10 ----
LIB, NAME = "Connector_JST", "JST_SH_BM04B-SRSS-TB_1x04-1MP_P1.00mm_Vertical"
j = pcbnew.FootprintLoad(f"{FPDIR}/{LIB}.pretty", NAME)
j.SetFPID(pcbnew.LIB_ID(LIB, NAME))
j.SetReference("J10"); j.SetValue("Qwiic")
for k, v in (("LCSC", ""), ("MPN", "JST BM04B-SRSS-TB"),
             ("Description", "optional Qwiic / STEMMA QT socket (JST SH 4-pin, vertical), parallel to J8: "
                             "1 GND | 2 3V3 | 3 SDA | 4 SCL")):
    j.SetField(k, v); j.GetField(k).SetVisible(False)
j.SetPath(pcbnew.KIID_PATH("/" + SYM_UUID))
j.SetSheetname("/"); j.SetSheetfile("universal-weather-node-v4-light.kicad_sch")
j.SetPosition(V(J10_X, J10_Y)); j.SetOrientationDegrees(0)
j.Value().SetVisible(False)
PADNET = {"1": "GND", "2": "+3V3", "3": "/SDA_EXT", "4": "/SCL_EXT"}
for pad in j.Pads():
    if pad.GetNumber() in PADNET: pad.SetNet(net(PADNET[pad.GetNumber()]))
b.Add(j)
def silk(text, x, y, angle=0, h=0.8):
    t = pcbnew.PCB_TEXT(b); t.SetText(text); t.SetLayer(pcbnew.F_SilkS)
    t.SetTextSize(pcbnew.VECTOR2I(mm(h), mm(h))); t.SetTextThickness(mm(0.12))
    t.SetTextAngleDegrees(angle); t.SetPosition(V(x, y)); b.Add(t)
    return t
r = j.Reference()
r.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); r.SetTextThickness(mm(0.12))
r.SetTextAngleDegrees(90); r.SetPosition(V(111.35, 119.0))
silk("QWIIC", 112.45, 117.8, 90)


# ---- new copper ----
def trk(n, w, layer, *pts):
    for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
        t = pcbnew.PCB_TRACK(b); t.SetStart(V(x1, y1)); t.SetEnd(V(x2, y2))
        t.SetWidth(mm(w)); t.SetLayer(layer); t.SetNet(net(n)); b.Add(t)


def via(n, x, y, d=0.8, drill=0.4):
    v = pcbnew.PCB_VIA(b); v.SetPosition(V(x, y)); v.SetWidth(mm(d)); v.SetDrill(mm(drill)); v.SetNet(net(n)); b.Add(v)


D1Y, D3Y = 116.21 + DY, 114.34 + DY         # D19 pads 1 / 2 and pad 3
PY = J10_Y + 1.325                          # J10 signal pads
# SDA_EXT: R16.1 -> D19.1, and J10.3 under the socket body to D19.1 (no via)
trk("/SDA_EXT", 0.3, F, (100.84, 116.06), (102.89, D1Y), (104.59, D1Y))
trk("/SDA_EXT", 0.3, F, (106.9, PY), (106.9, 116.6), (105.9, 115.6), (104.59, 115.6), (104.59, D1Y))
# SCL_EXT: J8.3 up into J10.4 (jog right, clear of J10.3), J10.4 on to R17.1 and up to D19.2
trk("/SCL_EXT", 0.3, F, (107.5, 125.0), (107.5, 121.0), (107.9, 120.6), (107.9, PY))
trk("/SCL_EXT", 0.3, F, (107.9, 119.56), (114.84, 119.56))
trk("/SCL_EXT", 0.3, F, (107.9, PY), (107.9, D1Y + 1.0), (106.9, D1Y), (106.5, D1Y))
# +3V3: J10.2 down to J8.1
trk("+3V3", 0.4, F, (105.9, PY), (105.9, 120.3), (103.8, 122.4), (101.9, 122.4), (100.5, 123.8), (100.5, 125.0))
# GND: J10.1 to a via into the bottom pour; D19.3 to the stitching via at (106.95, 110.95)
trk("GND", 0.4, F, (104.9, PY), (102.5, PY)); via("GND", 102.5, PY)
trk("GND", 0.4, F, (105.55, D3Y), (106.74, 110.95), (106.95, 110.95))

# ---- silkscreen: J8 texts around J10, revision ----
for d in b.GetDrawings():
    if d.GetClass() != "PCB_TEXT" or d.GetLayer() != pcbnew.F_SilkS: continue
    t, pos = d.GetText(), d.GetPosition()
    if t.startswith("Rev 1.0"):
        d.SetText(t.replace("Rev 1.0", "Rev 1.1", 1))
    elif t == "I2C BME280" and near(pos, 102.78, 118.75, 0.1):
        d.SetText("I2C"); d.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); d.SetTextThickness(mm(0.12))
        d.SetPosition(V(99.15, 118.75))
    elif t in ("3V3", "SDA", "SCL", "GND") and abs(pcbnew.ToMM(pos.y) - 120.36) < 0.05 and 99 < pcbnew.ToMM(pos.x) < 112:
        d.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); d.SetTextThickness(mm(0.12))
        d.SetPosition(pcbnew.VECTOR2I(pos.x, mm(120.95)))
# references the move pushed onto J10 or onto each other
def ref(refname, x, y, angle=None, h=None):
    t = FPS[refname].Reference()
    if h: t.SetTextSize(pcbnew.VECTOR2I(mm(h), mm(h))); t.SetTextThickness(mm(0.12))
    if angle is not None: t.SetTextAngleDegrees(angle)
    t.SetPosition(V(x, y))
ref("D19", 107.8, 113.5, angle=90, h=0.8)  # right of D19, below D13's value (C8's reference stays above D19)
ref("D13", 111.6, 110.5, angle=90)        # right of D13 (was under J10)
# back-side reference: revision and the new connector
for d in b.GetDrawings():
    if d.GetClass() != "PCB_TEXT" or d.GetLayer() != pcbnew.B_SilkS: continue
    t = d.GetText()
    if "LIGHT REV 1.0" in t: d.SetText(t.replace("LIGHT REV 1.0", "LIGHT REV 1.1"))
    elif "J7: screw 2p, J9: 3p" in t: d.SetText(t.replace("J7: screw 2p, J9: 3p", "J7: screw 2p, J9: 3p, J10: Qwiic opt."))
j8r = FPS["J8"].Reference()
j8r.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8))); j8r.SetTextThickness(mm(0.12)); j8r.SetPosition(V(97.0, 118.75))

filler = pcbnew.ZONE_FILLER(b); filler.Fill(b.Zones())
pcbnew.SaveBoard(PCB, b)
print("saved", PCB)
