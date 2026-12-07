"""
News Clock case - parametric CadQuery model -> STEP (opens in PTC Creo).

Parts (each prints without supports, face-down on the bed):
  1. bezel      - front frame with screen window; holds the display module
  2. back_shell - box behind the display for the ESP32-S3 and wiring;
                  4 x M3 screws go through it and the display PCB into the bezel
  3. leg        - plug-in easel leg; pushes into a socket in the back shell and
                  holds the clock leaning back TILT_ANGLE degrees (print it flat)

All dimensions in mm. Values marked (MEASURE) are typical for 3.5" ST7796 SPI
modules and MUST be replaced by measurements of the actual parts before printing.

Run:  python case_model.py            -> writes STEP files + preview PNGs next to this file
"""
import math
import os
import sys

import cadquery as cq

OUT_DIR = os.path.dirname(os.path.abspath(__file__))

# ---------------------------------------------------------------- display module
# 3.5" ST7796S SPI module, from the vendor drawing (portrait drawing, used in
# LANDSCAPE here, so drawing width/height are swapped).
PCB_W, PCB_H, PCB_T = 94.84, 59.15, 1.2        # display PCB outline / thickness
GLASS_W, GLASS_H, GLASS_T = 85.00, 55.26, 2.4   # TFT glass panel on the PCB front (2.40 +-0.1)
GLASS_OFF_X, GLASS_OFF_Y = 0.0, 0.0             # glass centre vs PCB centre (drawing: 1.98 / ~1.91 margins)
ACTIVE_W, ACTIVE_H = 73.44, 48.96               # visible pixels (480 x 320)
ACTIVE_OFF_X, ACTIVE_OFF_Y = 0.0, 0.0           # (VERIFY) drawing does not give the A.A. offset
HOLE_DX, HOLE_DY = 90.01, 48.00                 # mounting-hole spacing (centre to centre)
HOLE_D = 3.0                                    # PCB hole diameter -> M2.5 screws
HEADER_SIDE = "left"                            # 9-pin SPI header edge, seen from the FRONT
BACK_PARTS_T = 2.0                              # SMD parts / FPC connectors on the PCB back

# ---------------------------------------------------------------- ESP32-S3 board (YD-ESP32-S3, from photos)
# Header pins removed, wires soldered to the pads. The board lies FACE DOWN
# (components towards the back plate) on ribs, USB edge against the right side
# wall (seen from the front). BOOT / RST are reachable through holes in the back.
ESP_L, ESP_W, ESP_T = 63.0, 28.0, 1.6   # PCB length (USB edge .. module end) x width x thickness
ESP_ANT = 6.0                            # WROOM antenna overhang beyond the PCB end
ESP_RIB_H = 5.5                          # ribs: clear the 3.2 mm USB-C receptacles + module underneath
ESP_WALL_GAP = 0.3                       # gap between USB edge and the inner side wall
ESP_POS_Y = 0.0                          # board centre, up/down (seen from the front)
# Buttons, measured from the photos (+-1.5 mm): distance from the USB edge, and
# from the long edge with the GND/GND/19/20... pin row (placed at the BOTTOM).
BOOT_FROM_USB, BOOT_FROM_EDGE = 31.0, 5.0
RST_FROM_USB, RST_FROM_EDGE = 31.0, 10.5
BUTTON_HOLE_D = 4.0

# Depth behind the display: ribs 5.5 + PCB 1.6 + soldered wires ~6 + display back parts 2 (+ margin)
BACK_SPACE = 16.0
USB_W, USB_H = 27.0, 7.5   # one opening for both USB-C ports (~15 mm apart) incl. plug overmoulds
USB_SIDE = "right"         # wall the USB cable leaves through, seen from the front
USB_POS = ESP_POS_Y        # opening centred on the board
USB_Z = ESP_RIB_H - 1.6    # receptacle centre above the floor (3.2 mm tall, under the PCB)
BOOT_HOLE = True

# ---------------------------------------------------------------- case parameters
WALL = 2.4                 # side wall thickness (6 perimeters of a 0.4 nozzle)
FRONT = 2.0                # bezel front plate thickness
CLR = 0.4                  # clearance around the PCB / glass
WINDOW_MARGIN = 0.8        # window bigger than the active area on each side
CORNER_R = 5.0             # outer corner radius
SCREW_PILOT = 2.1          # M2.5 self-tapping pilot hole in the bezel standoffs
SCREW_CLEAR = 2.9          # M2.5 clearance hole in the back shell
SCREW_HEAD_D, SCREW_HEAD_H = 5.2, 2.8
STANDOFF_D = 6.0           # bezel standoffs are trimmed where they would touch the glass
SPLIT_LIP = 1.2            # alignment lip where bezel and back shell meet
VENT_SLOTS = 4             # lower back plate, below the ESP32 board

# ---------------------------------------------------------------- derived
IN_W = PCB_W + 2 * CLR
IN_H = PCB_H + 2 * CLR
OUT_W = IN_W + 2 * WALL
OUT_H = IN_H + 2 * WALL
BEZEL_D = FRONT + GLASS_T + PCB_T            # bezel depth: front plate .. back face of the PCB
SHELL_D = BACK_SPACE + 2.0                   # back shell depth incl. 2 mm floor
HOLES = [(sx * HOLE_DX / 2, sy * HOLE_DY / 2) for sx in (-1, 1) for sy in (-1, 1)]


def fx(x_front_view):
    """Model x for a position given as seen from the FRONT of the clock.
    Parts are modelled with +Z pointing backwards, so the front view is mirrored in X."""
    return -x_front_view


def rounded_box(w, h, d, r):
    return cq.Workplane("XY").box(w, h, d, centered=(True, True, False)).edges("|Z").fillet(r)


def make_bezel():
    """Front frame. Z=0 is the front face (prints face-down), +Z goes backwards."""
    body = rounded_box(OUT_W, OUT_H, BEZEL_D, CORNER_R)
    # cavity for PCB + glass (open to the back)
    cavity = (cq.Workplane("XY").workplane(offset=FRONT)
              .center(0, 0).rect(IN_W, IN_H).extrude(BEZEL_D))
    body = body.cut(cavity)
    # pocket for the glass in the front plate area is the same cavity; window through the front
    window = (cq.Workplane("XY").center(fx(ACTIVE_OFF_X), ACTIVE_OFF_Y)
              .rect(ACTIVE_W + 2 * WINDOW_MARGIN, ACTIVE_H + 2 * WINDOW_MARGIN).extrude(FRONT))
    window = window.edges("|Z").fillet(1.0)
    body = body.cut(window)
    # standoffs from the front plate to the PCB front face, with pilot holes
    for (x, y) in HOLES:
        boss = (cq.Workplane("XY").workplane(offset=FRONT).center(fx(x), y)
                .circle(STANDOFF_D / 2).extrude(GLASS_T))
        # pilot continues 1.5 mm into the front plate (0.5 mm skin left) for more thread grip
        pilot = (cq.Workplane("XY").workplane(offset=FRONT - 1.5).center(fx(x), y)
                 .circle(SCREW_PILOT / 2).extrude(GLASS_T + 1.5))
        body = body.union(boss).cut(pilot)
    # keep the glass free: cut the glass pocket (with clearance) through the standoffs
    glass_pocket = (cq.Workplane("XY").workplane(offset=FRONT).center(fx(GLASS_OFF_X), GLASS_OFF_Y)
                    .rect(GLASS_W + 2 * CLR, GLASS_H + 2 * CLR).extrude(GLASS_T))
    body = body.cut(glass_pocket)
    # alignment lip: thin inner rim that slides into the back shell
    lip = (cq.Workplane("XY").workplane(offset=BEZEL_D)
           .rect(IN_W + 2 * (WALL / 2) - 0.2, IN_H + 2 * (WALL / 2) - 0.2)
           .rect(IN_W, IN_H).extrude(SPLIT_LIP))
    body = body.union(lip)
    # wedge foot under the bezel so the clock sits flat at TILT_ANGLE
    return body.union(wedge_foot(0.0, BEZEL_D))


def esp_board_box():
    """(x_min, x_max, y_min, y_max) of the ESP32 PCB in FRONT-VIEW coordinates."""
    x_max = IN_W / 2 - ESP_WALL_GAP          # USB edge at the right inner wall
    x_min = x_max - ESP_L
    return x_min, x_max, ESP_POS_Y - ESP_W / 2, ESP_POS_Y + ESP_W / 2


def make_esp_holder():
    """Two support ribs + side guides + an end stop for the ESP32 board (shell coordinates)."""
    x_min, x_max, y_min, y_max = esp_board_box()
    floor = 2.0
    cx = fx((x_min + x_max) / 2)
    holder = None
    # support ribs under both long edges (the pin pads, 1 mm from the edge). Interrupted
    # under the USB receptacles and around the buttons so nothing presses on them.
    seg = [(x_min + 2.0, x_max - 36.0), (x_max - 26.0, x_max - 9.0)]
    for y in (y_min + 1.2, y_max - 1.2):
        for (a, b) in seg:
            rib = (cq.Workplane("XY").workplane(offset=floor).center(fx((a + b) / 2), y)
                   .rect(b - a, 2.0).extrude(ESP_RIB_H))
            holder = rib if holder is None else holder.union(rib)
    # side guides: 1.6 mm walls just outside both long edges, up past the PCB top
    guide_h = ESP_RIB_H + ESP_T + 1.0
    for y in (y_min - 0.25 - 0.8, y_max + 0.25 + 0.8):
        for xs in (x_min + 8.0, x_max - 12.0):           # two short guides per side
            g = (cq.Workplane("XY").workplane(offset=floor).center(fx(xs), y)
                 .rect(8.0, 1.6).extrude(guide_h))
            holder = holder.union(g)
    # end stop at the module end (under the PCB end, the antenna overhangs above it)
    stop = (cq.Workplane("XY").workplane(offset=floor).center(fx(x_min - 0.25 - 0.8), (y_min + y_max) / 2)
            .rect(1.6, 12.0).extrude(ESP_RIB_H + ESP_T * 0.6))
    return holder.union(stop)


def make_esp_mock():
    """ESP32 board + module + antenna, for previews only (shell coordinates)."""
    x_min, x_max, y_min, y_max = esp_board_box()
    z0 = 2.0 + ESP_RIB_H                      # PCB underside (components hang below it)
    pcb = (cq.Workplane("XY").workplane(offset=z0).center(fx((x_min + x_max) / 2), (y_min + y_max) / 2)
           .rect(ESP_L, ESP_W).extrude(ESP_T))
    module = (cq.Workplane("XY").workplane(offset=z0 - 3.1)
              .center(fx(x_min + 25.5 / 2 - ESP_ANT), (y_min + y_max) / 2)
              .rect(25.5, 18.0).extrude(3.1))
    usb = (cq.Workplane("XY").workplane(offset=z0 - 3.2).center(fx(x_max - 3.5), (y_min + y_max) / 2)
           .rect(7.0, 24.0).extrude(3.2))
    return pcb.union(module).union(usb)


def make_back_shell():
    """Back box. Z=0 is the outside of the back plate (prints on it), +Z towards the display."""
    body = rounded_box(OUT_W, OUT_H, SHELL_D, CORNER_R)
    cavity = cq.Workplane("XY").workplane(offset=2.0).rect(IN_W, IN_H).extrude(SHELL_D)
    body = body.cut(cavity)
    # recess for the bezel lip
    recess = (cq.Workplane("XY").workplane(offset=SHELL_D - SPLIT_LIP - 0.2)
              .rect(IN_W + WALL + 0.2, IN_H + WALL + 0.2).extrude(SPLIT_LIP + 0.2))
    body = body.cut(recess)
    # screw posts from the floor up to the PCB back face, with counterbored clearance holes
    post_h = SHELL_D - 2.0
    for (x, y) in HOLES:
        post = cq.Workplane("XY").workplane(offset=2.0).center(x, y).circle(STANDOFF_D / 2).extrude(post_h)
        body = body.union(post)
        hole = cq.Workplane("XY").center(x, y).circle(SCREW_CLEAR / 2).extrude(SHELL_D)
        head = cq.Workplane("XY").center(x, y).circle(SCREW_HEAD_D / 2).extrude(SCREW_HEAD_H)
        body = body.cut(hole).cut(head)
    # USB opening
    if USB_SIDE in ("bottom", "top"):
        y = -OUT_H / 2 if USB_SIDE == "bottom" else OUT_H / 2
        usb = (cq.Workplane("XZ", origin=(fx(USB_POS), y, 2.0 + USB_Z))
               .rect(USB_W, USB_H).extrude(WALL * 3, both=True))
    else:
        # model x is mirrored relative to the front view (see fx())
        x = fx(-OUT_W / 2) if USB_SIDE == "left" else fx(OUT_W / 2)
        usb = (cq.Workplane("YZ", origin=(x, USB_POS, 2.0 + USB_Z))
               .rect(USB_W, USB_H).extrude(WALL * 3, both=True))
    usb = usb.edges("|Y" if USB_SIDE in ("bottom", "top") else "|X").fillet(1.5)
    body = body.cut(usb)
    # BOOT button access hole (poke with a pen / paper clip)
    body = body.union(make_esp_holder())
    if BOOT_HOLE:
        # paper-clip holes under the BOOT and RST buttons (board is face down)
        x_min, x_max, y_min, y_max = esp_board_box()
        for from_usb, from_edge in ((BOOT_FROM_USB, BOOT_FROM_EDGE), (RST_FROM_USB, RST_FROM_EDGE)):
            hole = (cq.Workplane("XY").center(fx(x_max - from_usb), y_min + from_edge)
                    .circle(BUTTON_HOLE_D / 2).extrude(2.0))
            body = body.cut(hole)
    # ventilation slots in the LOWER part of the back plate (the leg socket is up top)
    slot_len, slot_w, pitch = OUT_W * 0.5, 2.0, 4.0
    for i in range(VENT_SLOTS):
        yy = -IN_H / 2 + 2.5 + i * pitch
        if yy > -15.0:                       # stay below the ESP32 board / button holes
            break
        slot = cq.Workplane("XY").center(0, yy).slot2D(slot_len, slot_w).extrude(2.0)
        body = body.cut(slot)
    # leg socket: built in case coordinates, then mapped back to shell coordinates
    body_case = to_case(body).union(leg_socket_block()).cut(leg_channel())
    body_case = body_case.union(wedge_foot(BEZEL_D, CASE_D))      # wedge foot under the shell
    return from_case(body_case)


# ---------------------------------------------------------------- plug-in easel leg
# Case coordinates: front face Z=0, +Z towards the back, +Y up, bottom at Y=-OUT_H/2.
# Standing on a table, the clock leans back TILT_ANGLE degrees, resting on the
# bottom front edge of the bezel and on the foot of the leg. The table plane in
# case coordinates is  y = -OUT_H/2 + z * tan(angle).
CASE_D = BEZEL_D + SHELL_D      # total case depth
TILT_ANGLE = 15.0               # lean back from vertical (degrees)
LEG_OUT = 30.0                  # leg foot distance behind the back plate (case Z), for stability
LEG_ATTACH_Y = 19.0             # where the leg enters the back plate (above the ESP32 board)
LEG_T = 4.0                     # leg thickness
TONGUE_W, TONGUE_L = 14.0, 10.0 # tongue that plugs into the socket
LEG_W = 40.0                    # leg width outside the case
SOCKET_CLR = 0.2                # snug push fit (use 0.3 if your printer over-extrudes)
SOCKET_WALL = 2.4


def to_case(shell_shape):
    """Back-shell coordinates -> case coordinates (same transform as the assembly)."""
    return shell_shape.mirror("XY").translate((0, 0, CASE_D))


def from_case(case_shape):
    return case_shape.translate((0, 0, -CASE_D)).mirror("XY")


def leg_frame():
    a = math.radians(TILT_ANGLE)
    # foot point on the table, LEG_OUT behind the back plate
    z_t = CASE_D + LEG_OUT
    y_t = table_y(z_t)
    A = (LEG_ATTACH_Y, CASE_D)                       # (y, z) where the leg axis meets the back plate
    dy, dz = y_t - A[0], z_t - A[1]
    l = math.hypot(dy, dz)
    u = (dy / l, dz / l)                             # leg axis: out of the case, down to the table
    n = (u[1], -u[0])                                # leg thickness direction
    return a, A, u, n


def _yz_prism(pts, width, x0=0.0):
    """Polygon in the (y, z) plane, extruded +-width/2 along X."""
    return (cq.Workplane("YZ", origin=(x0, 0, 0)).polyline(pts).close()
            .extrude(width / 2, both=True))


def _band(t0, t1, half_t, width):
    """Rectangle along the leg axis from t0 to t1 (mm along u), +-half_t thick, extruded in X."""
    a, A, u, n = leg_frame()
    p = lambda t, s: (A[0] + t * u[0] + s * n[0], A[1] + t * u[1] + s * n[1])
    return _yz_prism([p(t0, -half_t), p(t1, -half_t), p(t1, half_t), p(t0, half_t)], width)


def table_y(z):
    """Table plane in case coordinates: through the back-bottom edge, rising
    towards the back by TILT_ANGLE (the case leans back on its wedge foot)."""
    return -OUT_H / 2 - (CASE_D - z) * math.tan(math.radians(TILT_ANGLE))


def wedge_foot(z0, z1):
    """Solid between the case bottom (y = -OUT_H/2) and the table plane, for z0..z1,
    full case width minus the corner rounds."""
    pts = [(-OUT_H / 2 + 0.01, z0), (table_y(z0), z0), (table_y(z1), z1), (-OUT_H / 2 + 0.01, z1)]
    foot = _yz_prism(pts, OUT_W - 2 * CORNER_R)
    return foot


def below_table(extra=0.0):
    y_at = lambda z: table_y(z) - extra
    return _yz_prism([(y_at(-100), -100), (y_at(300), 300), (-400, 300), (-400, -100)], 400)


def leg_channel():
    """Hole for the tongue: through the back plate and into the socket block."""
    return _band(-(TONGUE_L + SOCKET_CLR), 6.0, LEG_T / 2 + SOCKET_CLR, TONGUE_W + 2 * SOCKET_CLR)


def leg_socket_block():
    """Solid sleeve inside the shell around the channel (closed at the inner end)."""
    block = _band(-(TONGUE_L + SOCKET_CLR + SOCKET_WALL), 0.0,
                  LEG_T / 2 + SOCKET_CLR + SOCKET_WALL, TONGUE_W + 2 * (SOCKET_CLR + SOCKET_WALL))
    z0 = BEZEL_D + SPLIT_LIP + 0.5
    inside = (cq.Workplane("XY").workplane(offset=z0)
              .rect(IN_W, IN_H).extrude(CASE_D - z0))             # keep it inside the shell
    return block.intersect(inside)


def make_leg():
    """Easel leg in case coordinates (lay it flat on its wide face to print)."""
    tongue = _band(-TONGUE_L, 3.0, LEG_T / 2, TONGUE_W)
    body = _band(3.0, 120.0, LEG_T / 2, LEG_W)
    leg = tongue.union(body).cut(below_table())        # foot cut parallel to the table
    return leg.edges("|Y or |Z").fillet(0.8) if False else leg


def place_on_table(shape):
    """Case coordinates -> table coordinates (Z up, table at Z=0, front edge at Y=0, +Y back)."""
    a = TILT_ANGLE
    return (shape.translate((0, -table_y(0.0), 0))       # table plane at the case front -> X axis
            .rotate((0, 0, 0), (1, 0, 0), 90 + a)        # stand the case up ...
            .rotate((0, 0, 0), (0, 0, 1), 180))          # ... facing the viewer at -Y, top leaning back


def make_display_mock():
    """Dark slab where the display glass sits (for previews only)."""
    return (cq.Workplane("XY").workplane(offset=FRONT - 0.3).center(fx(GLASS_OFF_X), GLASS_OFF_Y)
            .rect(GLASS_W, GLASS_H).extrude(GLASS_T + 0.3))


def export(shape, name):
    path = os.path.join(OUT_DIR, f"{name}.step")
    cq.exporters.export(shape, path)
    print("wrote", path)
    return path


if __name__ == "__main__":
    bezel = make_bezel()
    shell = make_back_shell()
    leg = make_leg()
    export(bezel, "newsclock_bezel")
    export(shell, "newsclock_back_shell")
    export(leg, "newsclock_leg")
    old_stand = os.path.join(OUT_DIR, "newsclock_stand.step")
    if os.path.exists(old_stand):
        os.remove(old_stand)                             # replaced by the plug-in leg
    asm = cq.Assembly(name="newsclock_case")
    asm.add(place_on_table(bezel), name="bezel", color=cq.Color(0.15, 0.15, 0.17))
    asm.add(place_on_table(to_case(shell)), name="back_shell", color=cq.Color(0.3, 0.3, 0.33))
    asm.add(place_on_table(leg), name="leg", color=cq.Color(0.45, 0.47, 0.52))
    asm.add(place_on_table(make_display_mock()), name="display_mock", color=cq.Color(0.05, 0.08, 0.16))
    asm_path = os.path.join(OUT_DIR, "newsclock_case_assembly.step")
    asm.export(asm_path) if hasattr(asm, "export") else asm.save(asm_path)
    print("wrote", asm_path)
    print(f"outer size: {OUT_W:.1f} x {OUT_H:.1f} x {CASE_D:.1f} mm")
