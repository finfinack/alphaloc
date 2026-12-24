"""USB-only FeatherWing stack. Run with FreeCAD's Python."""
from argparse import ArgumentParser
from dataclasses import dataclass, replace

from cases import (BACK, BOARD_Z, DISPLAY_Y, FACE, FIT, PATCH, PATCH_HEIGHT, V, WALL,
                   Part, box, join, rounded, write_plate)
from feather import FeatherMount
from mounts import RADIO_HEIGHT, RADIO_LENGTH
from pockets import PocketCase, STRIP, V3

WIDTH = 39.5
START = 1.1  # USB end of PCB, measured from the outside of the end wall
STACK_WITH_PINS = 32  # measured from the pin tips to the top of the stack
PIN_LENGTH = 2.0  # estimated projection below the S3, already inside the floor gap
STACK_HEIGHT = STACK_WITH_PINS - PIN_LENGTH
DEPTH = BOARD_Z + STACK_HEIGHT + 1.5 + FACE
# Adafruit OLED FeatherWing LCD1 active centre (26.726, 12.367) on a
# 22.86 mm wide PCB. Rotate the whole stack with the socket facing -Y.
CX = WIDTH/2 + (12.367 - 11.43)
SCREEN_Y = START + 26.726
RADIO_Y = 16
# X3's origin is 2.667 mm from the edge. Its shell reaches 3.81 mm forward.
PORT_Y = START + 2.667 - 3.81
PORT_Z = BOARD_Z + 1.6 + 1.65
SLIDE = 1.15  # start behind the USB wall
LIFT = 1.6    # slide above the locating pins, then seat the board
MOUNT = FeatherMount(CX, START)
LATCH_Y = (12, 44)


class DirectUSB(PocketCase):
    """Flush S3 port with room to slide the socket over the locating pins."""

    def keeper(self):
        return None

    def end_relief(self):
        # Leave 0.8 mm of wall in front of the boards. Keep both corners
        # and the floor at full thickness. Continue through the lower lid rib.
        return box(self.board.cx-12, START-FIT, BACK, 24, 4, self.depth-FACE-BACK)

    def usb_bay(self, body):
        # Rounded end opening like v0, centred on the S3 rather than the OLED.
        # Extra space above the socket for the slide over the pins.
        aperture = rounded(self.board.cx-6.5, PORT_Z-2.75, -WALL-1, 13, 6.5, WALL+2, 1.8)
        aperture.rotate(V(), V(1, 0, 0), 90)
        return body.cut(self.end_relief()).cut(aperture)

    def socket(self):
        return box(self.board.cx-4.5, PORT_Y, PORT_Z-1.65, 9, START-PORT_Y, 3.3)

    def check_port(self, base, gauges):
        self.board.check_seating(base, gauges, self.depth, slide_by=SLIDE, lift_by=LIFT)
        # Clearance through the end wall for a plug approaching along +Y.
        plug = box(self.board.cx-5, -10, PORT_Z-2, 10, 10+START, 4)
        if base.common(plug).Volume > 1e-5:
            raise ValueError("Blocked USB-C plug")


@dataclass(frozen=True)
class WingCase(DirectUSB):
    board = MOUNT
    lid_style: str = "thick"
    arm_depth = 14.4  # no display frame, stop at the antenna cap height
    tip_relief = 0

    @property
    def patch_x(self):
        return 17.5  # split shelf near the GPS Wing's u.FL connector

    def clips(self):
        for side in (-1, 1):
            for y in LATCH_Y:
                yield side, y

    def carrier(self):
        return None  # the OLED plugs directly into the GPS stacking headers

    def mounts(self, body):
        body = MOUNT.mounts(body)
        return self.patch_guides(self.radio_guides(body, RADIO_Y))

    def lid(self, logo_width, dot_diameter):
        lid, word, dot = super().lid(logo_width, dot_diameter)
        lid = lid.cut(self.end_relief())
        if self.lid_style != "rail":  # The left rail itself caps the Wi-Fi pocket.
            stop = box(WALL+.3, 23, self.tray, 1.6, 12, self.depth-FACE-self.tray)
            lid = join(lid, stop)
        return lid.removeSplitter(), word, dot

    def latch_spans(self):
        """Start and length along each side. Only the 6 mm hooks enter the slots."""
        if self.lid_style == "rail":
            return [(side, LATCH_Y[0]-5, LATCH_Y[1]-LATCH_Y[0]+10) for side in (-1, 1)]
        half = 5 if self.lid_style in ("wide", "thick") else 3
        return [(side, y-half, 2*half) for side, y in self.clips()]

    def envelopes(self):
        z = self.radio_floor
        return {
            "Feathers": MOUNT.envelope(STACK_HEIGHT+1),
            "Socket": self.socket(),
            "GPS": box(self.patch_x-PATCH/2, self.patch_y, self.patch_floor,
                       PATCH, PATCH_HEIGHT, PATCH),
            "WiFi": box(WALL, RADIO_Y, z, STRIP, RADIO_LENGTH, RADIO_HEIGHT),
            "Feed": box(WALL+STRIP, RADIO_Y-8, z+2.3, 4, 20, RADIO_HEIGHT-2.3),
        }

    def check_mounts(self, parts):
        base = parts["Base"]
        gauges = self.envelopes()
        self.check_release(parts, gauges)
        if self.lid_style in ("wide", "thick", "rail"):
            for side, y, length in self.latch_spans():
                x = WALL if side < 0 else self.width-7
                section = box(x, y, self.depth-11, 7-WALL, length, 1)
                arms = parts["Lid"].common(section).Solids
                if len(arms) != 1 or abs(arms[0].BoundBox.YLength-length) > 1e-5:
                    raise ValueError(f"Invalid {self.lid_style} arm at x={x}, y={y}")
                if side < 0:
                    continue
                # Check clearance between hooks too, including extra tip travel.
                reach = 6.3 if self.lid_style == "thick" else 5.3
                space = box(self.width-reach, y, self.depth-15, reach-WALL, length, 10)
                for name, obj in gauges.items():
                    if space.common(obj).Volume > 1e-5:
                        raise ValueError(f"{name} blocks the {self.lid_style} arm at y={y}")
        if self.lid_style == "flex":
            # At full release the tip moves farther than the catch shoulder.
            for side, y in self.clips():
                if side > 0:
                    section = box(self.width-7, y-3, self.depth-15, 7, 6, 1)
                    ends = parts["Lid"].common(section).Solids
                    if len(ends) != 2 or abs(ends[0].distToShape(ends[1])[0]-1.8) > 1e-5:
                        raise ValueError(f"Unexpected snap travel at y={y}")
        self.check_port(base, gauges)
        for name, gap in (("WiFi", .7), ("GPS", .5)):
            antenna = gauges[name].copy()
            antenna.translate(V(0, 0, gap+.05))
            if antenna.common(parts["Lid"]).Volume < 1e-5:
                raise ValueError(f"Lid fails to retain {name}")
        for name in ("GPS", "WiFi", "Feed"):
            b = gauges[name].optimalBoundingBox()
            path = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength, self.depth)
            if base.common(path).Volume > 1e-5:
                raise ValueError(f"Blocked {name} insertion")
        coax = box(self.patch_x-3, self.patch_y-4, self.patch_floor+9, 6, 4, self.depth)
        if base.common(coax).Volume > 1e-5:
            raise ValueError("Blocked GPS cable path")


WING = WingCase("wing", WIDTH, 70.5, DEPTH, False, (9.6, 26.4), (0, SCREEN_Y-DISPLAY_Y))

if __name__ == "__main__":
    parser = ArgumentParser()
    lids = parser.add_mutually_exclusive_group()
    for style in ("flex", "wide", "thick", "rail"):
        lids.add_argument(f"--{style}-lid", dest="lid_style", action="store_const", const=style,
                          help=f"Export only the {style} lid")
    lids.add_argument("--extras", action="store_true", help="Also export a PCB mount fit sample")
    args = parser.parse_args()
    style = args.lid_style
    case = replace(WING, lid_style=style) if style else WING
    pieces = case.build(34.5, 2.25)
    case.check_mounts(pieces)
    V3.mkdir(exist_ok=True)
    if style:
        del pieces["Base"]
        write_plate(V3 / f"wing-{style}-lid.3mf", pieces, offsets={"Lid": (108, 93)})
    else:
        Part.makeCompound(list(pieces.values())).exportStep(str(V3 / "wing.step"))
        write_plate(V3 / "wing.3mf", pieces, offsets={"Base": (84, 93), "Lid": (133, 93)})
        if args.extras:
            # Keep all four mounts and the USB lip. Leave the sides open for release.
            sample = pieces["Base"].common(box(CX-15, 0, 0, 30, 53.5, 9))
            if not sample.isValid() or len(sample.Solids) != 1:
                raise ValueError("Invalid Wing mount sample")
            MOUNT.check_seating(sample, WING.envelopes(), DEPTH, slide_by=SLIDE, lift_by=LIFT)
            write_plate(V3 / "wing-mount-test.3mf", {"Base": sample}, offsets={"Base": (113, 101)})
