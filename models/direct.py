"""Upright v4 cases with the Wing's externally accessible USB-C socket."""
from dataclasses import dataclass, replace
from shutil import copyfile

from battery import (X, Z, axial, check_battery, saddles, switch_frame,
                     switch_gauge, switch_mount, tie_gauge)
from cases import (BACK, BOARD_Z, FIT, OUT, RGB_OFFSET, WALL, Part, V, box,
                   cylinder, join, prism, write_plate)
from feather import PCB, FeatherMount
from mounts import RetainedCase
from pockets import V3
from wing import LIFT, PORT_Y, PORT_Z, SLIDE, START, DirectUSB

V4 = OUT / "v4"
S3_LENGTH = 50.8  # actual PCB edge, inside the 51 mm stack envelope


class DisplayCase(DirectUSB):
    board = FeatherMount(21.6, START)
    logo_inset = 16
    frame_start = 5
    frame_end = 56.3
    frame_openings = ((8, 11), (38, 14))
    display_y = 29
    radio_y = 18.3
    radio_right = False

    @property
    def pillars(self):
        return [(x, y) for x in (5.25, self.width-5.25) for y in (7.55, 53.8)]

    def clips(self):
        for side in (-1, 1):
            for y in (22, 44):
                yield side, y

    def lid(self, logo_width, dot_diameter):
        lid, word, dot = super().lid(logo_width, dot_diameter)
        return lid.cut(self.end_relief()).removeSplitter(), word, dot

    def carrier(self):
        frame = super().carrier()
        # Leave the centre channel open down to the back of the patch.
        notch = box(self.patch_x-3.5, self.patch_y-4.3, self.tray-1, 7, 5, 4)
        return frame.cut(notch).removeSplitter()

    def mounts(self, body):
        # Retain the frame posts and GPS guides, omitting the cable keeper rails.
        return self.patch_guides(RetainedCase.mounts(self, body))

    def board_mounts(self, body):
        # Two low blocks take USB insertion load at the S3 edge. Leave the
        # patch guide's 7 mm centre channel open and slide over the tops.
        body = self.board.mounts(body)
        y = self.board.start + S3_LENGTH + FIT
        height = BOARD_Z + LIFT - .2 - BACK
        for x in (self.patch_x-8.5, self.patch_x+3.5):
            body = join(body, box(x, y, BACK, 5, 3.5, height))
        return body

    def check_stops(self, base):
        # Probe only the straight rear edge, independent of all four pins.
        # Even at maximum lift under the hooks, both stops must still engage.
        rear = self.board.start + S3_LENGTH
        for shift, lift, expected in ((FIT-.05, 0, 0), (FIT+.05, FIT, 2)):
            edge = box(self.board.cx-9.5, rear+shift-.1, BOARD_Z+lift, 19, .1, PCB)
            contacts = base.common(edge).Solids
            if len(contacts) != expected or any(s.BoundBox.XLength < 2.5 for s in contacts):
                raise ValueError("Unexpected S3 rear stop contact")
        channel = box(self.patch_x-3.5, rear, BACK, 7, self.patch_y-rear, self.depth)
        if base.common(channel).Volume > 1e-5:
            raise ValueError("Blocked GPS lead between S3 stops")

    def radio_cap(self, frame):
        x = self.width-WALL-1.25 if self.radio_right else WALL+.25
        return join(frame, box(x, 29, self.tray, 1, 9, 2))

    def mirror(self, solid):
        return solid.mirror(V(self.width/2, 0, 0), V(1, 0, 0))

    def radio_guides(self, body):
        if self.radio_right:
            return self.mirror(super().radio_guides(self.mirror(body), self.radio_y))
        return super().radio_guides(body, self.radio_y)

    def envelopes(self):
        gauges = super().envelopes()
        del gauges["Plug"], gauges["Jacket"]
        if not self.rgb:
            gauges["Display socket"] = gauges.pop("Socket")
        gauges["Socket"] = self.socket()
        if self.radio_right:
            for name in ("WiFi", "Feed"):
                gauges[name] = self.mirror(gauges[name])
        return gauges

    def check_mounts(self, parts):
        RetainedCase.check_mounts(self, parts)
        gauges = self.envelopes()
        self.check_release(parts, gauges)
        self.check_port(parts["Base"], gauges)
        self.check_stops(parts["Base"])
        # Trial 26 × 17 × 9 mm right-angle overmould, cable exiting either way.
        for left in (8, 18):
            boot = box(self.board.cx-left, PORT_Y-17, PORT_Z-4.5, 26, 17, 9)
            if parts["Base"].common(boot).Volume > 1e-5:
                raise ValueError("Blocked USB-C elbow")
        b = gauges["GPS"].optimalBoundingBox()
        path = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength, self.depth)
        coax = box(self.patch_x-3, self.patch_y-4, self.patch_floor+9, 6, 4, self.depth)
        if any(parts[key].common(p).Volume > 1e-5 for key in ("Base", "Frame") for p in (path, coax)):
            raise ValueError("Blocked GPS patch or cable")
        for name, stop, gap in (("WiFi", "Frame", .7), ("GPS", "Lid", .5)):
            raised = gauges[name].copy()
            raised.translate(V(0, 0, gap+.05))
            if raised.common(parts[stop]).Volume < 1e-5:
                raise ValueError(f"Unrestrained {name} antenna")
        if not self.rgb and parts["Frame"].distToShape(gauges["Glass"])[0] < .19:
            raise ValueError("Compact clips too close to OLED glass")


class RGBCase(DisplayCase):
    display_y = 38.6
    frame_end = 63
    radio_right = True  # keep the antenna clear of the left M2 screws

    @property
    def pillars(self):
        return [(self.width-5.25, 7.55), (self.width-5.25, 60), (5.25, 26), (5.25, 51)]

    @property
    def frame_stops(self):
        # The left locating pins sit under the display. Put the lid stops
        # beside the lower and upper corners instead of through the PCB.
        return [*self.pillars[:2], (8.25, 10), (8.25, 63.2)]

    def carrier(self):
        frame = super().carrier()
        # Continue the frame under the stop past the upper left OLED corner.
        return join(frame, cylinder(8.25, 63.2, self.tray, 4, 2)).removeSplitter()

    def clips(self):
        yield -1, 10.6
        yield -1, 67.6
        yield 1, 22
        yield 1, 44


TIES = (36, 63)
POWER_Y = 64.9
PACK_Y = 15.3
REAR = (29.2, 67.8)


@dataclass(frozen=True)
class BackupCase(DisplayCase):
    radius: float = 9.5
    length: float = 69
    board = FeatherMount(19.5, START)
    patch_x = 18.5
    display_y = 37.6
    frame_start = 8
    frame_end = 70.6
    radio_y = 24

    @property
    def pillars(self):
        return [(4.55, 19.25), (self.width-5.25, 10.8), REAR]

    def clips(self):
        yield -1, 10.6
        yield -1, 78.4
        yield 1, 28
        yield 1, 51

    def finish_latches(self, lid):
        lid = super().finish_latches(lid)
        # Clear the outer face of the offset patch guide.
        return lid.cut(box(4.05, 72, self.depth-16, 2, 13, 12)).removeSplitter()

    def carrier(self):
        return switch_frame(super().carrier(), self.tray, POWER_Y)

    def shell(self):
        body = super().shell()
        # Brace the isolated rear post against the GPS guide.
        body = join(body, box(REAR[0]-.8, REAR[1], BACK, 1.6, 4, self.tray-BACK))
        # Add a local recess for the JST lead, keeping the USB corner intact.
        profile = [(1.2, 5), (2.3, 5), (2.3, 15.1), (1.2, 14)]
        relief = prism([V(x, 6, z) for x, z in profile], V(0, 11, 0))
        body = saddles(body.cut(relief), self.radius, self.length, PACK_Y, TIES)
        return switch_mount(body, POWER_Y)

    def envelopes(self):
        gauges = super().envelopes()
        # Turn the coax inboard just above the front left post.
        gauges["Feed"] = gauges["Feed"].common(box(0, 21.8, 0, 10, 23, self.depth))
        gauges["Switch"] = switch_gauge(POWER_Y)
        gauges["Pack"] = axial(PACK_Y, self.radius, self.length)
        gauges["JST"] = box(3.8, 8.4, 6.6, 4.2, 7.2, 5)
        # Across the open USB end above the stack, then down the left wall.
        gauges["Leads"] = join(box(X-1.8, 4, Z-.7, 3.6, PACK_Y-4, 11.9),
                               box(6, 3.5, 23.5, X-5, 4, 3),
                               box(14, 4.4, 25, 22, 8, 6),  # optional inline JST pair
                               box(2.6, 4, 19, 4.5, 3.4, 5.3),
                               box(2.55, 5.5, 12, 2, 5, 8),
                               box(1.4, 6.2, 8, 2.3, 7.8, 5),
                               box(3, 10, 8, .8, 3, 3.4))
        for y in TIES:
            gauges[f"Tie {y}"] = tie_gauge(y)
        return gauges

    def check_mounts(self, parts):
        super().check_mounts(parts)
        gauges = self.envelopes()
        # The side-facing JST jack moves with the S3 during insertion.
        b = gauges["JST"].optimalBoundingBox()
        drop = box(b.XMin, b.YMin+SLIDE, b.ZMin+LIFT, b.XLength, b.YLength, self.depth)
        slide = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength+SLIDE, b.ZLength+LIFT)
        if any(parts["Base"].common(path).Volume > 1e-5 for path in (drop, slide)):
            raise ValueError("Blocked battery jack insertion")
        check_battery(parts, gauges, self.depth, self.radius, self.length, PACK_Y, POWER_Y, ties=TIES)


COMPACT = DisplayCase("compact", 45, 73, 38, False, (13.6, 8.2), (0, 1.5))
RGB = RGBCase("rgb", 50, 80, 39.5, True, (29.6, 29.6), (RGB_OFFSET, 0))
BACKUP = BackupCase("rgb-battery", 56, 88, 39.5, True, RGB.window, RGB.offset)
SHORT = replace(BACKUP, name="rgb-battery-65", radius=9.2, length=65)


def export(case):
    parts = case.build(42 if case.rgb else 37, 2.9 if case.rgb else 2.5)
    case.check_mounts(parts)
    target = (V4 / "battery" if isinstance(case, BackupCase) else V4) / case.name
    target.parent.mkdir(parents=True, exist_ok=True)
    write_plate(target.with_suffix(".3mf"), parts,
                offsets={"Base": (38, 80), "Lid": (102, 80), "Frame": (166, 80)})
    Part.makeCompound(list(parts.values())).exportStep(str(target.with_suffix(".step")))
    if case is COMPACT:
        # A short, open-sided coupon for testing a particular plug and PCB.
        sample = parts["Base"].common(box(case.board.cx-15, 0, 0, 30, 56, 13))
        # Cut away the slivers of the two left frame posts at the crop.
        sample = sample.cut(box(6, 2.5, BACK, 1.6, 54, 12)).removeSplitter()
        if not sample.isValid() or len(sample.Solids) != 1:
            raise ValueError("Invalid USB fit sample")
        case.check_port(sample, case.envelopes())
        case.check_stops(sample)
        write_plate(V4 / "usb-fit.3mf", {"Base": sample}, offsets={"Base": (110, 94)})


if __name__ == "__main__":
    for case in (COMPACT, RGB, SHORT, BACKUP):
        export(case)
    # Wing already has the direct port. Preserve its plate and assembled STEP exactly.
    for filename in ("wing.3mf", "wing.step"):
        copyfile(V3 / filename, V4 / filename)
