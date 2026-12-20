"""USB-only FeatherWing stack. Run with FreeCAD's Python."""
from cases import (BACK, BOARD_LENGTH, BOARD_WIDTH, BOARD_X, BOARD_Y, BOARD_Z,
                   DISPLAY_Y, FACE, FIT, PATCH, PATCH_HEIGHT, V, WALL, Part, box,
                   cylinder, join, rounded, write_plate)
from mounts import RADIO_HEIGHT, RADIO_LENGTH, S3_HOLES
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
SLIDE = 1.15  # lower the Feather behind the wall, then slide toward USB


class WingCase(PocketCase):
    @property
    def patch_x(self):
        return 17.5  # split shelf near the GPS Wing's u.FL connector

    def clips(self):
        for side in (-1, 1):
            for y in (12, 44):
                yield side, y

    def carrier(self):
        return None  # the OLED plugs directly into the GPS stacking headers

    def keeper(self):
        return None  # external cable plugs directly into the Feather

    def mounts(self, body):
        for x, y in S3_HOLES:
            x, y = x + CX-BOARD_X, y + START-BOARD_Y
            pad = cylinder(x, y, BACK, 4.6, BOARD_Z-BACK)
            if y > START+BOARD_LENGTH/2:
                # Clear the last solder joint while the S3 slides into place.
                pad = pad.cut(box(x-3, y-3, 0, 6, 1.6, BOARD_Z+1))
            body = join(body, pad)
            body = body.cut(cylinder(x, y, 1, 1.7, BOARD_Z))
        return self.patch_guides(self.radio_guides(body, RADIO_Y))

    def end_relief(self):
        # Leave 0.8 mm of wall in front of the boards. Keep both corners
        # and the floor at full thickness. Continue through the lower lid rib.
        return box(CX-12, START-FIT, BACK, 24, 4, self.depth-FACE-BACK)

    def lid(self, logo_width, dot_diameter):
        lid, word, dot = super().lid(logo_width, dot_diameter)
        stop = box(WALL+.3, 23, self.tray, 1.6, 12, self.depth-FACE-self.tray)
        return join(lid.cut(self.end_relief()), stop).removeSplitter(), word, dot

    def usb_bay(self, body):
        # Rounded end opening like v0, centred on the S3 rather than the OLED.
        aperture = rounded(CX-6.5, PORT_Z-2.75, -WALL-1, 13, 5.5, WALL+2, 1.8)
        aperture.rotate(V(), V(1, 0, 0), 90)
        return body.cut(self.end_relief()).cut(aperture)

    def envelopes(self):
        z = self.radio_floor
        return {
            "Feathers": box(CX-BOARD_WIDTH/2, START, BOARD_Z, BOARD_WIDTH,
                            BOARD_LENGTH, STACK_HEIGHT+1),  # extra 1 mm for controls
            "Socket": box(CX-4.5, PORT_Y, PORT_Z-1.65, 9, START-PORT_Y, 3.3),
            "GPS": box(self.patch_x-PATCH/2, self.patch_y, self.patch_floor,
                       PATCH, PATCH_HEIGHT, PATCH),
            "WiFi": box(WALL, RADIO_Y, z, STRIP, RADIO_LENGTH, RADIO_HEIGHT),
            "Feed": box(WALL+STRIP, RADIO_Y-8, z+2.3, 4, 20, RADIO_HEIGHT-2.3),
        }

    def check_mounts(self, parts):
        base = parts["Base"]
        gauges = self.envelopes()
        self.check_release(parts, gauges)
        # Include the socket's through-hole shell tabs below the PCB.
        tabs = box(CX-5.5, START+.4, BOARD_Z-2.3, 11, 6.5+SLIDE, 2.3)
        if base.common(tabs).Volume > 1e-5:
            raise ValueError("Blocked USB-C solder tabs")
        # Extend the solder envelopes back to the initial insertion position.
        for x, count in ((CX-10.16, 12), (CX+10.16, 16)):
            first = START + 44.45 - (count-1)*2.54
            tails = box(x-1, first-1, BOARD_Z-2.3, 2, (count-1)*2.54+2+SLIDE, 2.3)
            if base.common(tails).Volume > 1e-5:
                raise ValueError("Blocked S3 solder tails")
        for name, gap in (("WiFi", .7), ("GPS", .5)):
            antenna = gauges[name].copy()
            antenna.translate(V(0, 0, gap+.05))
            if antenna.common(parts["Lid"]).Volume < 1e-5:
                raise ValueError(f"Lid fails to retain {name}")
        for name, gauge in gauges.items():
            b = gauge.optimalBoundingBox()
            if name in ("Feathers", "Socket"):
                swept = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength+SLIDE, b.ZLength)
                if base.common(swept).Volume > 1e-5:
                    raise ValueError(f"Blocked {name} slide")
            offset = SLIDE if name == "Socket" else 0
            path = box(b.XMin, b.YMin+offset, b.ZMin, b.XLength, b.YLength, self.depth)
            if base.common(path).Volume > 1e-5:
                raise ValueError(f"Blocked {name} insertion")
        coax = box(self.patch_x-3, self.patch_y-4, self.patch_floor+9, 6, 4, self.depth)
        if base.common(coax).Volume > 1e-5:
            raise ValueError("Blocked GPS cable path")
        # Clearance through the end wall for a plug approaching along +Y.
        plug = box(CX-5, -10, PORT_Z-2, 10, 10+START, 4)
        if base.common(plug).Volume > 1e-5:
            raise ValueError("Blocked USB-C plug")


WING = WingCase("wing", WIDTH, 70.5, DEPTH, False, (9.6, 26.4), (0, SCREEN_Y-DISPLAY_Y))

if __name__ == "__main__":
    pieces = WING.build(34.5, 2.25)
    WING.check_mounts(pieces)
    V3.mkdir(exist_ok=True)
    Part.makeCompound(list(pieces.values())).exportStep(str(V3 / "wing.step"))
    write_plate(V3 / "wing.3mf", pieces, offsets={"Base": (84, 93), "Lid": (133, 93)})
