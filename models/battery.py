"""Optional RGB v3 battery bay. Run with the same FreeCAD Python as pockets.py."""
from argparse import ArgumentParser
from dataclasses import dataclass, replace
from math import sqrt

from cases import (BACK, FACE, RGB_OFFSET, WALL, Part, V, box, cylinder, join,
                   prism, rounded, write_plate)
from mounts import RADIO_HEIGHT, RADIO_LENGTH
from pockets import END_GAP, SLOT, STRIP, V3, PocketCase

DEST = V3 / "battery"
X, Y, Z = 42.5, 23.3, 13.35  # pack axis starts at the lead end
TIES = (36, 56)
FRONT = (5.25, 17.1)
REAR = (29.2, 75.8)
RADIO_X = 11
SW_X, SW_Y, SW_Z = 2.7, 48, 24.2  # switch face, travel centre and pin plane
SW_LENGTH, SW_DEPTH, SW_HEIGHT = 8.5, 3.9, 4
SW_SEAT = SW_Z - SW_DEPTH/2
SW_LIP = .75
SW_REAR = 7.8  # existing frame relief ends 0.2 mm before the Feather


def switch_mount(body, y=SW_Y):
    """Slide the prewired switch outwards, then seat it under the frame."""
    x, z = SW_X, SW_Z
    # Leave a full-width lip under the terminals. The body drops behind it
    # with 0.25 mm of play and can be lifted out before fitting the frame.
    shelf = box(WALL, y-5.8, BACK, SW_REAR-WALL, 11.6, 24.8-BACK)
    shelf = shelf.cut(box(x, y-4.5, SW_SEAT, SW_HEIGHT+.25, 9, 4))
    shelf = shelf.cut(box(x, y-4.5, SW_SEAT+SW_LIP, 6, 9, 4))
    # The taller opening permits insertion above the installed board.
    body = join(body, shelf).cut(box(-1, y-3.2, z-1.85, x+2, 6.4, 5))
    # Keep the guards 0.5 mm beyond the slider with 45 degree ramps.
    guard = 4-x+.5
    for start in (z-2.6-(2*guard+1), z+4):
        profile = [(0, 0), (-guard, guard), (-guard, guard+1), (0, 2*guard+1)]
        body = join(body, prism([V(a, y-5.5, start+b) for a, b in profile],
                                V(0, 11, 0)))
    # Recessed O toward USB, I toward the GPS end.
    def disc(radius):
        return Part.makeCylinder(radius, .8, V(-.2, y-8, z), V(1, 0, 0))
    return body.cut(disc(2).cut(disc(1.15))).cut(box(-.2, y+7.5, z-2, .8, 1, 4))


def switch_frame(frame, tray, y=SW_Y):
    """The display frame traps the switch and leaves the pin row open."""
    # Thicken the bridge on the outside, short of the display PCB.
    frame = join(frame, box(2.7, y-6, tray+2, 3.6, 12, .6))
    pocket = box(2, y-4.55, tray-1, SW_REAR-2, 9.1,
                 SW_Z+SW_DEPTH/2+.25-tray+1)
    wires = box(SW_REAR, y-3.55, tray-1, 6, 7.1, 1.55)
    return frame.cut(join(pocket, wires)).removeSplitter()


def switch_gauge(y=SW_Y, *, sweep_x=0, sweep_z=0):
    # Travel envelope and solder sleeves are assumptions. Gauge the whole
    # pin row, including 5 mm of straight terminals and the two wire tails.
    x, z = SW_X, SW_Z
    return join(box(x, y-SW_LENGTH/2, SW_SEAT, SW_HEIGHT+sweep_x, SW_LENGTH, SW_DEPTH+sweep_z),
                box(x-4, y-2.7, z-1.4, 4+sweep_x, 5.4, 2.8+sweep_z),
                box(x+SW_HEIGHT, y-3.35, z-.9, 5+sweep_x, 6.7, 1.8+sweep_z),
                box(x+SW_HEIGHT+5, y-3, z-.7, 3+sweep_x, 6, 1.4+sweep_z))


def axial(y, radius, length):
    return Part.makeCylinder(radius, length, V(X, y, Z), V(0, 1, 0))


def tunnel(y, width, inner, outer, half_span=9.6, height=Z):
    # An arc through the foot turns the tie up at both mouths. Leave a
    # continuous skin under the tunnel and bridge only its narrow width.
    ring = axial(y-width/2, outer, width).cut(axial(y-width/2-1, inner, width+2))
    return ring.common(box(X-half_span, y-width/2, 0, 2*half_span, width, height))


def tie_gauge(y):
    """A 2.5 × 1 mm band with its locking head on the inboard shoulder."""
    foot = tunnel(y, 2.5, 10.9, 11.9, 12, Z-4.8)
    ring = axial(y-1.25, 10.65, 2.5).cut(axial(y-2, 9.65, 4))
    top = ring.common(box(X-11, y-2, Z, 22, 4, 12))
    head = box(X-10.85, y-2.4, 20.6, 4.2, 4.8, 4)
    sides = []
    for s in (-1, 1):
        points = [(sqrt(r*r-4.8**2), Z-4.8) for r in (10.9, 11.9)]
        points.extend([(10.65, Z), (9.65, Z)])
        sides.append(prism([V(X+s*x, y-1.25, z) for x, z in points], V(0, 2.5, 0)))
    return join(foot, *sides, top, head)


def saddles(body, radius, length, start=Y, ties=TIES):
    for y in ties:
        foot = rounded(X-9.6, y-6, BACK, 19.2, 12, 7.6, 1.4)
        foot = foot.cut(axial(y-7, radius+.15, 14))
        body = join(body, foot).cut(tunnel(y, 3.6, 10.65, 12.15))
    # Brace both end stops toward the plug, leaving the centre open for wires.
    for left in (X-4.4, X+2):
        profile = [(start-8.8, BACK), (start-.3, BACK),
                   (start-.3, BACK+12), (start-1.5, BACK+12)]
        body = join(body, prism([V(left, y, z) for y, z in profile], V(2.4, 0, 0)))
    return join(body, box(X-7, start+length+.3, BACK, 14, 70.3-length, 12))


@dataclass(frozen=True)
class BatteryCase(PocketCase):
    radius: float = 9.5
    length: float = 69

    @property
    def patch_x(self):
        return 18.5

    @property
    def pillars(self):
        # Leave a wire path below the board and move the far right post
        # between the Feather stack and the GPS cradle.
        return [FRONT, *super().pillars[1:3], REAR]

    def radio_cap(self, frame):
        return frame  # The lid rib now closes the radio pocket.

    def finish_latches(self, lid):
        lid = super().finish_latches(lid)
        # Keep 0.4 mm around the front socket and the Wi-Fi lead beside it.
        socket = cylinder(*FRONT, self.tray, 4.4, self.depth-FACE-self.tray)
        feed = box(RADIO_X-6.4, WALL, self.tray, 2, STRIP+4.4,
                   self.radio_floor+RADIO_HEIGHT+.4-self.tray)
        # Taper behind the rear hook to clear the offset GPS guide by 0.3 mm.
        profile = [(4.9, 3.1), (4.05, 5.1), (4.05, 15), (6, 15), (6, 3.1)]
        gps = prism([V(x, self.height-17, self.depth-z) for x, z in profile], V(0, 12, 0))
        return lid.cut(socket).cut(feed).cut(gps).removeSplitter()

    def carrier(self):
        # Extend the frame around the two relocated blind sockets.
        frame = join(super().carrier(),
                     rounded(2.7, 14.5, self.tray, 6.2, 6, 2, 1.5),
                     rounded(25.6, 71.8, self.tray, 7.2, 7, 2, 1.5))
        for x, y in (FRONT, REAR):
            frame = frame.cut(cylinder(x, y, self.tray-1, 2.35, 2.9))
        return switch_frame(frame, self.tray)

    @property
    def radio_floor(self):
        return self.seam-2-.7-RADIO_HEIGHT

    def radio_guides(self, body):
        # Across the USB wall above the angled plug, feed pointing left.
        x, z = RADIO_X-END_GAP, self.radio_floor
        length = RADIO_LENGTH+2*END_GAP
        rail = box(x-1.45, WALL, BACK, length+2.9, SLOT+1.2, z+13.7-BACK)
        rail = rail.cut(box(x, WALL, z, length, SLOT, RADIO_HEIGHT+1))
        rail = rail.cut(box(x-1.5, WALL, z+2, 14.1, SLOT+1.5, RADIO_HEIGHT))
        return join(body, rail)

    def shell(self):
        body = super().shell()
        # Tie the freestanding post into the back of the GPS channel.
        body = join(body, box(REAR[0]-.8, REAR[1], BACK, 1.6, 4, self.tray-BACK))
        # Local relief for the bend immediately behind the JST housing.
        profile = [(1.2, 5), (2.3, 5), (2.3, 15.1), (1.2, 14)]
        relief = prism([V(x, 19.5, z) for x, z in profile], V(0, 19, 0))
        return switch_mount(saddles(body.cut(relief), self.radius, self.length))

    def envelopes(self):
        parts = super().envelopes()
        z = self.radio_floor
        parts["WiFi"] = box(RADIO_X, WALL, z, RADIO_LENGTH, STRIP, RADIO_HEIGHT)
        parts["Feed"] = box(RADIO_X-6, WALL+STRIP, z+2.3, 18, 4, RADIO_HEIGHT-2.3)
        parts["Pack"] = axial(Y, self.radius, self.length)
        parts["Switch"] = switch_gauge()
        parts["JST"] = box(3.8, 29.3, 6.6, 4.2, 7.2, 5)
        # Gauge a continuous route over the USB boot, around the post and
        # along the left wall. The inline connector space is optional.
        parts["Leads"] = join(box(X-1.8, 12, Z-.7, 3.6, Y-12, 4.8),
                              box(8.4, 12, 14, X-8, 2, 3.4),
                              box(8.4, 12, 14, 2.3, 9.8, 3.4),
                              box(2.5, 19.5, 8, 8.2, 2.3, 9.4),
                              box(1.4, 20, 8, 2.3, 14, 3.4),
                              box(3, 31, 8, .8, 3, 3.4),
                              box(14, 9, 13.6, 22, 8, 6))
        for y in TIES:
            parts[f"Tie {y}"] = tie_gauge(y)
        return parts

    def check_mounts(self, parts):
        super().check_mounts(parts)
        gauges = self.envelopes()
        check_battery(parts, gauges, self.depth, self.radius, self.length, Y, SW_Y,
                      cable_parts=("Plug", "Keeper"))


def check_battery(parts, gauges, depth, radius, length, start, switch_y, *, cable_parts=(), ties=TIES):
    # Lower inboard, push through the slot above the board, then drop
    # behind the lip. The frame goes on last and prevents lifting.
    lower = switch_gauge(switch_y, sweep_z=depth)
    lower.translate(V(4.3, 0, 1.2))
    slide = switch_gauge(switch_y, sweep_x=4.3)
    slide.translate(V(0, 0, 1.2))
    for path in (lower, slide, switch_gauge(switch_y, sweep_z=1.2)):
        for obj in (parts["Base"], gauges["Feathers"]):
            if path.common(obj).Volume > 1e-5:
                raise ValueError("Switch insertion blocked")
    # Test the lip without the frame, including a partly lifted switch.
    for dx, dz, blocked in ((.15, 0, False), (.4, 0, True),
                            (.4, SW_LIP-.1, True), (.4, SW_LIP+.1, False)):
        shifted = gauges["Switch"].copy()
        shifted.translate(V(dx, 0, dz))
        if (shifted.common(parts["Base"]).Volume > 1e-5) != blocked:
            raise ValueError(f"Unexpected switch stop at offset {dx}, lift {dz}")
    raised = gauges["Switch"].copy()
    raised.translate(V(0, 0, SW_LIP))
    if raised.common(parts["Frame"]).Volume < 1e-5:
        raise ValueError("Switch can lift over lip with frame fitted")
    for name, part in gauges.items():
        if not part.isValid() or len(part.Solids) != 1:
            raise ValueError(f"Invalid clearance gauge for {name}")
    sweep = join(gauges["Pack"], box(X-radius, start, Z, 2*radius,
                                     length, depth))
    for name in ("Base", "Feathers", "GPS", *cable_parts):
        if sweep.common((parts | gauges)[name]).Volume > 1e-5:
            raise ValueError(f"Blocked pack insertion at {name}")
    for y in ties:
        if parts["Frame"].distToShape(gauges[f"Tie {y}"])[0] < .49:
            raise ValueError(f"Too little clearance above tie at {y}")
        for side in (-1, 1):
            entry = box(X+side*10.35-.75, y-1.8, 6, 1.5, 3.6, depth)
            if parts["Base"].common(entry).Volume > 1e-5:
                raise ValueError(f"Blocked tie entry at {y}")


RGB = BatteryCase("rgb-battery", 56, 96, 39.5, True, (29.6, 29.6), (RGB_OFFSET, 0))

if __name__ == "__main__":
    parser = ArgumentParser()
    parser.add_argument("--extras", action="store_true", help="Also export a saddle test")
    args = parser.parse_args()
    DEST.mkdir(exist_ok=True)
    short = replace(RGB, name="rgb-battery-65", radius=9.2, length=65)
    for model in (short, RGB):
        pieces = model.build(42, 2.9)
        model.check_mounts(pieces)
        target = DEST / model.name
        Part.makeCompound(list(pieces.values())).exportStep(str(target.with_suffix(".step")))
        write_plate(target.with_suffix(".3mf"), pieces,
                    offsets={"Base": (38, 80), "Lid": (102, 80),
                             "Frame": (166, 80), "Keeper": (166, 150)})
    if args.extras:
        sample = pieces["Base"].common(box(29, 28, 0, 27, 16, 14))
        write_plate(DEST / "saddle-test.3mf", {"Base": sample}, offsets={"Base": (114, 120)})
