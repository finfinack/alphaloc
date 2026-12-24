"""Build the insert-free v2 prototypes without replacing the original plates."""
from cases import (BACK, BOARD_X, BOARD_Y, BOARD_Z, CASES, OUT, WALL,
                   Case, Part, box, cylinder, join, write_plate)

V2 = OUT / "v2"
# Feather coordinates rotated so USB faces the short bottom wall.
# USB-end holes are 2.5 mm. The far pair on the S3 are 2.2 mm and asymmetric.
S3_HOLES = ((BOARD_X-8.89, BOARD_Y+2.54), (BOARD_X+8.89, BOARD_Y+2.54),
            (BOARD_X-9.525, BOARD_Y+48.26), (BOARD_X+9.5885, BOARD_Y+48.26))
RADIO_Y = 34.5
RADIO_LENGTH = 32
RADIO_HEIGHT = 14
SLOT = 1.65  # bare PCB edges, including unused adhesive and liner
END_GAP = .35
PIN = 1.8


class RetainedCase(Case):
    @property
    def radio_floor(self):
        return self.tray - RADIO_HEIGHT - .7

    def radio_guides(self, body):
        """Drop the strip in from the open face with its feed toward USB."""
        y, end = RADIO_Y, RADIO_Y+RADIO_LENGTH
        z = self.radio_floor
        # Only the bottom 2 mm stop the cable end. From there to the open
        # face, the solder and coax have an unobstructed path past the wall.
        feed_stop = box(WALL, y-END_GAP-1.5, BACK, 1.5, 1.5, z+2-BACK)
        top_stop = box(WALL, end+END_GAP, BACK, 3.4, 1.4, self.tray-1-BACK)
        body = join(body, feed_stop, top_stop)
        # Two short edge guides rather than a tight slot over the solder.
        # Both feet rise from the back and are tied into the side wall.
        # Stay below the rear RGB mounting screw at y = 63.75.
        for start in (y+14, end-10):
            foot = box(WALL, start, BACK, SLOT+1.6, 4, z-BACK)
            fin = box(WALL+SLOT, start, z, 1.6, 4, self.tray-1-z)
            body = join(body, foot, fin)
        return join(body, box(WALL, y-END_GAP, BACK, 1.5, 3, z-BACK))

    def board_mounts(self, body):
        # Short corner pads keep the soldered header rows off the floor.
        for x, y in S3_HOLES:
            body = join(body, cylinder(x, y, BACK, 4.6, BOARD_Z-BACK))
            body = body.cut(cylinder(x, y, 1, 1.7, BOARD_Z))
        return body

    def mounts(self, body):
        for x, y in self.pillars:
            start = WALL if x < self.width/2 else x
            body = join(body, box(start, y-.7, BACK, 5.25-WALL, 1.4, self.tray-BACK),
                        cylinder(x, y, BACK, 4.4, self.tray-BACK),
                        cylinder(x, y, self.tray, PIN, 1.5))
        return self.radio_guides(self.board_mounts(body))

    @property
    def frame_stops(self):
        return self.pillars

    def carrier(self):
        frame = super().carrier()
        # The lid limits lift to 0.3 mm. Keep the underside of each original
        # clearance hole open as a socket for the 1.5 mm locating pin.
        for x, y in self.frame_stops:
            frame = join(frame, cylinder(x, y, self.tray+1.9, 3.6,
                                         self.depth-2.3-(self.tray+1.9)))
        return self.radio_cap(frame)

    def radio_cap(self, frame):
        # Extend the frame above the strip to stop it sliding back out.
        return join(frame, box(WALL+.25, RADIO_Y+4, self.tray, 1, 13, 2))

    def envelopes(self):
        parts = super().envelopes()
        z = self.radio_floor
        parts["WiFi"] = box(WALL, RADIO_Y, z, 1.3, RADIO_LENGTH, RADIO_HEIGHT)
        # Gauge the whole off-centre feed zone, including the bend before
        # the lower pillar. The cable need not align with a particular notch.
        parts["Feed"] = box(WALL+1.3, RADIO_Y-8, z+2.3, 4, 20, RADIO_HEIGHT-2.3)
        if self.rgb:
            for x in (self.display_x-16, self.display_x+16):
                for y in (self.display_y-19.75, self.display_y+19.75):
                    parts[f"M2 head {x}/{y}"] = cylinder(x, y, self.tray-1.7, 3.8, 1.7)
        return parts

    def check_mounts(self, parts):
        base, frame = parts["Base"], parts["Frame"]
        # A closed assembly may fit even if the feed cannot pass the guides.
        gauges = self.envelopes()
        for name in ("WiFi", "Feed"):
            b = gauges[name].optimalBoundingBox()
            sweep = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength, self.depth)
            if base.common(sweep).Volume > 1e-5:
                raise ValueError(f"{name} cannot slide down the wall")
        if abs(frame.distToShape(parts["Lid"])[0] - .3) > 1e-4:
            raise ValueError("Check frame stops against the lid")


def variants():
    for case in CASES:
        yield RetainedCase(case.name, case.width, case.height, 39.5 if case.rgb else case.depth,
                           case.rgb, case.window, case.offset)


if __name__ == "__main__":
    V2.mkdir(exist_ok=True)
    for case in variants():
        pieces = case.build(case.width-8, 2.9 if case.rgb else 2.5)
        case.check_mounts(pieces)
        target = V2 / case.name
        Part.makeCompound(list(pieces.values())).exportStep(str(target.with_suffix(".step")))
        write_plate(target.with_suffix(".3mf"), pieces)
        changed = ("Base", "Frame", "Keeper") if case.rgb else ("Base", "Frame")
        write_plate(V2 / (case.name+"-retrofit.3mf"), {key: pieces[key] for key in changed})
        if not case.rgb:
            # Shared test of antenna insertion and all four S3 pilot positions.
            sample = pieces["Base"].common(box(0, BOARD_Y, 0, 33, 52, case.tray-1))
            write_plate(V2 / "mount-test.3mf", {"Base": sample})
