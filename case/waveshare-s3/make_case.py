# Generates the STLs in this folder (needs: pip install cadquery shapely).
# Usage: python make_case.py <output folder>
# Case for the Waveshare ESP32-S3-Touch-LCD-2.8, landscape, USB on the left.
# Front frame: X right, Y up, Z out of the screen. Bezel front face at Z=0.
import cadquery as cq, math, sys
OUT = sys.argv[1]

W2, H2 = 48.5, 32.0          # half outer width / height of bezel and body
PLATE = 2.5                  # bezel front plate thickness
WALL = 2.2
# glass (case coords) and screen
GX0, GX1, GY = -39.53, 33.53, 25.27
WIN_X, WIN_Y = 29.4, 22.2    # half size of window (visible area 58.2 x 43.8 + margin)
# posts that hold the clamp bars, and the bars
POST_X = (-42.8, 37.0); POST_Y = 20.5; POST_D = 5.5
STANDOFF_X = (-32.9, 27.1)
POST_END = -12.3             # standoff ends are at -12.5: 0.2 mm squeeze
BAR_T, BAR_W = 3.0, 7.0
BAR_X0, BAR_X1 = -45.8, 40.0
# snap pins on the post ends hold the clamp bars
PIN_D, PIN_HOLE = 3.3, 3.5    # pin shaft, hole in the bar
BARB_D, BARB_LEN = 4.0, 1.75  # barb widest diameter, cone length
SLOT_W = 1.0                  # split in the pin so it can squeeze through
# snap clips: bezel hooks catch in windows in the body's side walls
# (side -1 = left/USB end, +1 = right/speaker end; y centre; width)
CLIPS = [(-1, 14.0, 7.0), (-1, -14.0, 7.0), (1, 21.5, 6.0), (1, -20.5, 6.0)]
CLIP_T, CLIP_GAP = 1.6, 0.15  # arm thickness, gap to the wall
HOOK, CATCH_Z, CLIP_END = 1.2, -8.9, -12.5
TILT = math.radians(18)

def bezel():
    b = cq.Workplane("XY").box(2 * W2, 2 * H2, PLATE, centered=(True, True, False)).translate((0, 0, -PLATE))
    b = b.edges("|Z").fillet(3)
    # window with a 45 degree chamfer on the front
    win = (cq.Workplane("XY").workplane(offset=-PLATE).rect(2 * WIN_X, 2 * WIN_Y)
           .workplane(offset=PLATE).rect(2 * WIN_X + 2 * 1.6, 2 * WIN_Y + 2 * 1.6).loft())
    win = win.union(cq.Workplane("XY").workplane(offset=-PLATE - 1).rect(2 * WIN_X, 2 * WIN_Y).extrude(PLATE - 0.9))
    b = b.cut(win)
    # ring that locates the glass
    gc = (GX0 + GX1) / 2
    gw, gh = GX1 - GX0 + 0.5, 2 * GY + 0.5
    ring = (cq.Workplane("XY").workplane(offset=-PLATE).center(gc, 0)
            .rect(gw + 2.4, gh + 2.4).extrude(-3.0)
            .cut(cq.Workplane("XY").workplane(offset=-PLATE).center(gc, 0).rect(gw, gh).extrude(-3.0)))
    b = b.union(ring)
    # posts
    for x in POST_X:
        for y in (-POST_Y, POST_Y):
            p = cq.Workplane("XY").workplane(offset=-PLATE).center(x, y).circle(POST_D / 2).extrude(POST_END + PLATE)
            b = b.union(p)
            # split snap pin: shaft through the bar, then a barb that holds it
            z_barb = POST_END - BAR_T - 0.15      # bar is pulled 0.15 mm onto the standoffs
            pin = cq.Workplane("XY").workplane(offset=POST_END).center(x, y).circle(PIN_D / 2).extrude(z_barb - POST_END)
            barb = (cq.Workplane("XY").workplane(offset=z_barb).center(x, y).circle(BARB_D / 2)
                    .workplane(offset=-BARB_LEN).circle(2.6 / 2).loft())
            b = b.union(pin).union(barb)
            tip = z_barb - BARB_LEN
            b = b.cut(cq.Workplane("XY").box(SLOT_W, 6, (POST_END + 1.0) - tip + 0.01, centered=(True, True, False))
                      .translate((x, y, tip - 0.01)))
    # snap clip arms with hooks
    for side, y, w in CLIPS:
        x_out = side * (W2 - WALL - CLIP_GAP)
        x_in = x_out - side * CLIP_T
        arm = (cq.Workplane("XY").box(CLIP_T, w, -PLATE - CLIP_END + 0.01, centered=(True, True, False))
               .translate(((x_out + x_in) / 2, y, CLIP_END)))
        hook = (cq.Workplane("XZ", origin=(0, y + w / 2, 0))
                .polyline([(x_out, CATCH_Z), (x_out + side * HOOK, CATCH_Z), (x_out, CLIP_END)]).close().extrude(w))
        b = b.union(arm).union(hook)
    return b

def bar():
    s = (cq.Workplane("XY").center((BAR_X0 + BAR_X1) / 2, 0)
         .slot2D(BAR_X1 - BAR_X0, BAR_W).extrude(BAR_T))
    for x in list(POST_X) + list(STANDOFF_X):
        s = s.cut(cq.Workplane("XY").center(x, 0).circle((PIN_HOLE if x in POST_X else 2.8) / 2).extrude(BAR_T))
    for x in POST_X:   # lead-in for the snap pins on the face towards the board
        s = s.cut(cq.Workplane("XY").workplane(offset=BAR_T - 0.6).center(x, 0).circle(PIN_HOLE / 2)
                  .workplane(offset=0.6).circle(PIN_HOLE / 2 + 0.6).loft())
    return s

def profile():
    # side profile (Y, Z) of the body; base leans back 18 degrees
    L = 60.0
    F0 = (-H2, -PLATE); F1 = (H2, -PLATE); F1b = (H2, -17.0)
    R0 = (-H2 + L * math.sin(TILT), -PLATE - L * math.cos(TILT))
    return [F0, F1, F1b, R0]

def body():
    from shapely.geometry import Polygon
    pts = profile()
    outer = Polygon(pts)
    inner = outer.buffer(-WALL, join_style=2)
    ip = list(inner.exterior.coords)[:-1]
    # open the front: push inner points on the front face forward
    ip = [(y, z + 5 if abs(z - (-PLATE - WALL)) < 0.01 else z) for (y, z) in ip]
    def prism(poly2d, x0, x1):
        wp = cq.Workplane("YZ", origin=(x0, 0, 0)).polyline(poly2d).close().extrude(x1 - x0)
        return wp
    o = prism(pts, -W2, W2)
    i = prism(ip, -W2 + WALL, W2 - WALL)
    b = o.cut(i)
    # trim anything in front of the front face
    b = b.cut(cq.Workplane("XY").box(300, 300, 50, centered=(True, True, False)).translate((0, 0, -PLATE)))
    # windows the bezel's clip hooks snap into
    for side, y, w in CLIPS:
        b = b.cut(cq.Workplane("XY").box(WALL + 2, w + 0.6, 4.0, centered=(True, True, False))
                  .translate((side * (W2 - WALL / 2), y, CATCH_Z - 4.0)))
    # USB slot, left wall, open at the front
    b = b.cut(cq.Workplane("XY").box(10, 13, 12, centered=(True, True, False)).translate((-W2, 0, -PLATE - 12 + 0.01)).translate((0, 0, 0)))
    # speaker guides on the right wall (speaker 30 x 20, slides in from the front)
    for y in (-15.8, 15.8):
        r = cq.Workplane("XY").box(7, 1.5, 26, centered=(False, True, False)).translate((W2 - WALL - 7, y, -PLATE - 28))
        b = b.union(r)
    # grille
    for iy in range(-4, 5):
        for iz in range(5):
            y = iy * 2.8; z = -PLATE - 6 - iz * 3.4 - (1.7 if iy % 2 else 0)
            b = b.cut(cq.Workplane("YZ", origin=(W2 - WALL - 0.5, y, z)).circle(0.9).extrude(WALL + 1))
    return b

bz, br, bd = bezel(), bar(), body()
# exports in print orientation
cq.exporters.export(bz.rotate((0, 0, 0), (1, 0, 0), 180), OUT + "/case_bezel.stl", tolerance=0.02, angularTolerance=0.1)
cq.exporters.export(br, OUT + "/case_clamp_bar.stl", tolerance=0.02, angularTolerance=0.1)
cq.exporters.export(bd.translate((0, 0, PLATE)).rotate((0, 0, 0), (1, 0, 0), 180), OUT + "/case_body.stl", tolerance=0.02, angularTolerance=0.1)
# assembled (front frame) for checks
cq.exporters.export(bz, OUT + "/asm_bezel.step")
cq.exporters.export(bd, OUT + "/asm_body.step")
bars = br.translate((0, -POST_Y, POST_END - BAR_T)).union(br.translate((0, POST_Y, POST_END - BAR_T)))
cq.exporters.export(bars, OUT + "/asm_bars.step")
print("done")
