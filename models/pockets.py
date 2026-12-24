"""Adhesive-free v3 of both upright cases. Run with FreeCAD's Python."""
from argparse import ArgumentParser

from cases import (BACK, CABLE_Y, CABLE_Z, FACE, FIT, OUT, PATCH,
                   PATCH_HEIGHT, STACK, V, WALL, Part, box, join, prism, write_plate)
from feather import FeatherMount
from mounts import RADIO_HEIGHT, RADIO_LENGTH, RADIO_Y, RetainedCase, variants

V3 = OUT / "v3"
SLOT = 1.2
STRIP = .95  # trial thickness with backing, not a measurement
END_GAP = .25
FLANGE = 5.5  # distance from outside wall to inside face of keeper


class PocketCase(RetainedCase):
    deep_snaps = True
    board = FeatherMount()
    radio_y = RADIO_Y
    lid_style = "thick"
    arm_depth = 12  # end the wide section 0.4 mm above the display frame
    tip_relief = .25

    def latch_spans(self):
        return [(side, y-5, 10) for side, y in self.clips()]

    def finish_latches(self, lid):
        """Reinforce the arms behind the original 6 mm catches and ramps."""
        if self.lid_style == "standard":
            return super().finish_latches(lid)
        w, d = self.width, self.depth
        spans = self.latch_spans()
        # Fixed arm, moving arm at the root and moving arm at the catch.
        left, right, tip = {
            "flex": (1.65, 1.35, 1),
            "rail": (1.65, 1.35, 1),
            "wide": (1.9, 1.6, 1.15),
            "thick": (2.4, 2, 1.6),
        }[self.lid_style]
        for side, y, length in spans:
            if self.lid_style != "flex":
                x, thickness = (2.5, left) if side < 0 else (w-2.5-right, right)
                lid = join(lid, box(x, y, d-self.arm_depth, thickness, length, self.arm_depth-FACE))
                if self.lid_style == "thick":
                    # Continue the backing only behind the hook through the frame slot.
                    start = x+.5 if side < 0 else x
                    lid = join(lid, box(start, y+2, d-14.9, thickness-.5, 6, 14.9-self.arm_depth))
            # Recess the rim for a second root radius and restore it before the seam.
            relief = [(1.1, FACE), (1.1, 3.1), (WALL, 4.2), (WALL, FACE)]
            points = [V(x if side < 0 else w-x, y-1, d-z) for x, z in relief]
            lid = lid.cut(prism(points, V(0, length+2, 0)))
        lid = lid.removeSplitter()
        for radius, xs in ((1, (2.5+left, w-2.5-right)), (.9, (2.5, w-2.5))):
            roots = [e for e in lid.Edges if abs(e.CenterOfMass.z-(d-FACE)) < 1e-5
                     and abs(e.BoundBox.YLength-spans[0][2]) < 1e-5
                     and any(abs(e.CenterOfMass.x-x) < 1e-5 for x in xs)]
            if len(roots) != len(spans):
                raise ValueError(f"Missing {self.name} latch roots")
            lid = lid.makeFillet(radius, roots)
        for side, y, length in spans:
            if side < 0:
                continue
            # Taper the moving arm. Ease the last 1.9 mm inside the 5.7 mm
            # frame recess so the end can travel farther than the shoulder.
            back = 2.5+tip
            end = back-self.tip_relief
            cut = [(2.5+right, 3), (back, 12.05), (back, 13), (end, 14.9),
                   (end, 15), (5, 15), (5, 3)]
            lid = lid.cut(prism([V(w-x, y, d-z) for x, z in cut], V(0, length, 0)))
            if self.lid_style == "flex":
                lid = join(lid, box(w-6.7, y, d-14.9, 1.4, length, 14.9-FACE))
        return lid.removeSplitter()

    def board_mounts(self, body):
        # Narrow the foot of the rear left frame post beside the S3 clip.
        # Keep its wall brace, then flare back out at 45° to the original seat.
        profile = [(5.2, BACK), (7.6, BACK), (7.6, 11.4), (5.2, 9)]
        relief = prism([V(x, 68.5, z) for x, z in profile], V(0, 5, 0))
        return self.board.mounts(body.cut(relief))

    def radio_guides(self, body, start=RADIO_Y):
        """A continuous pocket, open over the solder joint and cable exit."""
        y = start - END_GAP
        length = RADIO_LENGTH + 2*END_GAP
        z = self.radio_floor
        rail = box(WALL, y-1.45, BACK, SLOT+1.4, length+2.9, self.tray-1-BACK)
        rail = rail.cut(box(WALL, y, z, SLOT, length, RADIO_HEIGHT+1))
        rail = rail.cut(box(WALL, y-1.5, z+2, SLOT+1.5, 14.1, RADIO_HEIGHT))
        if self.rgb:
            # Clear the screw head under the upper left display spacer.
            rail = rail.cut(box(WALL, 61, self.tray-2.1, SLOT+1.5, 8, 4))
        return join(body, rail)

    def keeper(self):
        # Retain the same groove and print orientation. Leave room for two
        # returns inside the plug bay and a little clearance below the lid.
        w = self.width
        neck = box(w-WALL-.4, CABLE_Y-4.45, CABLE_Z, WALL+.2, 8.9,
                   self.seam-CABLE_Z-FIT)
        flange = box(w-FLANGE, CABLE_Y-5.7, CABLE_Z, FLANGE-WALL-FIT, 11.4,
                     self.depth-FACE-FIT-CABLE_Z)
        return join(neck, flange).cut(self.groove()).removeSplitter()

    @property
    def patch_floor(self):
        # The underside of the closed lid caps the front edge of the patch.
        return self.depth - FACE - .5 - PATCH

    def mounts(self, body):
        body = super().mounts(body)
        # Turn the two straight guides into L sections. Stop short of the
        # Compact plug, including when the plugged-in S3 is lowered into place.
        for y in (CABLE_Y-7.6, CABLE_Y+4.5):
            body = join(body, box(self.width-FLANGE-FIT-1.35, y, BACK,
                                  1.35, 3.1, self.tray-BACK))

        return self.patch_guides(body)

    def patch_guides(self, body):
        # Complete the split GPS shelf with two open-ended channels. Keep
        # the 7 mm centre relief open for the feed all the way to the floor.
        y = self.patch_y
        height = self.seam-.4-BACK
        for side in (-1, 1):
            x = self.patch_x + side*PATCH/2
            def edge(offset, start, width, length, h=height):
                left = x+offset if side > 0 else x-offset-width
                return box(left, start, BACK, width, length, h)
            body = join(body,
                        edge(-9, y-2.5, 9.5, 2.25),
                        edge(.25, y-2.5, 1.4, PATCH_HEIGHT+4.25),
                        edge(-1, y+PATCH_HEIGHT+.25, 2.65, 1.5),
                        edge(-3, y-.5, 3.5, PATCH_HEIGHT+1, self.patch_floor-BACK))
        return body

    def carrier(self):
        frame = super().carrier()
        if self.rgb:
            return frame
        # Restore the former pad height in solid plastic. Keep the centre
        # clear for the rear plug and the flex at the USB end.
        cx, y, z = self.display_x, self.display_y, self.tray
        for side in (-1, 1):
            x = cx-7.75 if side < 0 else cx+5.8
            frame = join(frame, box(x, y-6.5, z+7.8, 1.95, 13, .5))
            # A 0.7 mm gap separates each flexible arm from the solid ledge.
            outside = cx-7.75 if side < 0 else cx+7.25
            frame = frame.cut(box(outside, y-6.5, z+2, .5, 13, 6.4))
            for start in (y-7.9, y+6.7):
                frame = join(frame, box(x, start, z+2, 1.95, 1.2, 7.4))
            # Independent flexures catch 0.35 mm of each 0.55 mm PCB edge.
            # The leading ramp lets the board spread the fingers on entry.
            profile = [(7.95, 2), (9.05, 2), (9.05, 10.7), (8.15, 10.7),
                       (7.4, 10), (7.4, 9.65), (7.95, 9.65)]
            for start in (y-5, y+2.5):
                points = [V(cx+side*dx, start, z+dz) for dx, dz in profile]
                frame = join(frame, prism(points, V(0, 2.5, 0)))
        return frame.removeSplitter()

    def envelopes(self):
        parts = super().envelopes()
        parts["Feathers"] = self.board.envelope(STACK)
        z = self.radio_floor
        parts["WiFi"] = box(WALL, self.radio_y, z, STRIP, RADIO_LENGTH, RADIO_HEIGHT)
        parts["Feed"] = box(WALL+STRIP, self.radio_y-8, z+2.3, 4, 20, RADIO_HEIGHT-2.3)
        parts["GPS"] = box(self.patch_x-PATCH/2, self.patch_y, self.patch_floor,
                           PATCH, PATCH_HEIGHT, PATCH)
        if not self.rgb:
            x, y, z = self.display_x, self.display_y, self.tray+8.3
            parts["OLED"] = box(x-7.75, y-6.5, z, 15.5, 13, 1.1)
            parts["Glass"] = box(x-7.2, y-5.5, z+1.1, 14.4, 11.5, 2.4)
        return parts

    def check_release(self, parts, gauges):
        """Check each rigid catch locally, without predicting printed spring force."""
        obstacles = dict(gauges)
        if "Frame" in parts:
            obstacles["Frame"] = parts["Frame"]
        for side, y in self.clips():
            if side < 0:
                continue
            region = box(self.width-5, y-5, self.depth-15, 5, 10, 5)
            tip = parts["Lid"].common(region)
            # A 0.5 mm lift takes the shoulder 0.2 mm past the slot edge.
            # It should catch until depressed past 0.9 mm of engagement.
            for travel, blocked in ((0, True), (.85, True), (1.05, False)):
                raised = tip.copy()
                raised.translate(V(-travel, 0, .5))
                if (raised.common(parts["Base"]).Volume > 1e-5) != blocked:
                    raise ValueError(f"Unexpected catch at y={y}, travel={travel}")

            # Leave room behind the entire tab for the release stroke, including
            # the tip moving farther than the shoulder as the arm bends.
            space = box(self.width-5.4, y-3, self.depth-15, 5.4-WALL, 6, 10)
            if "Frame" in parts:
                # The 10 mm arm ends above the frame. Only its 6 mm tip enters the recess.
                space = join(space, box(self.width-5.4, y-5, self.depth-self.arm_depth,
                                        5.4-WALL, 10, self.arm_depth-5))
            for name, obj in obstacles.items():
                if space.common(obj).Volume > 1e-5:
                    raise ValueError(f"{name} blocks release at y={y}")

    def check_mounts(self, parts):
        super().check_mounts(parts)
        base, keeper = parts["Base"], parts["Keeper"]
        gauges = self.envelopes()
        self.check_release(parts, gauges)
        self.board.check_seating(base, gauges, self.depth)
        for name in ("GPS", "Plug"):
            b = gauges[name].optimalBoundingBox()
            path = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength, self.depth)
            if base.common(path).Volume > 1e-5:
                raise ValueError(f"Blocked {name} insertion")
        # The coax exits centrally through the split shelf. Check the path
        # down into the cradle with the cable attached.
        coax = box(self.patch_x-3, self.patch_y-4, self.patch_floor+9, 6, 4, self.depth)
        if base.common(coax).Volume > 1e-5:
            raise ValueError("Blocked GPS lead")
        if not self.rgb:
            gap = parts["Frame"].distToShape(gauges["Glass"])[0]
            if gap < .19:
                raise ValueError("Compact clips too close to OLED glass")
        # Extend the full keeper profile upwards but preserve the bottom
        # groove so the check includes an already installed cable.
        path = join(keeper, box(self.width-FLANGE, CABLE_Y-5.7, CABLE_Z+3,
                                FLANGE-WALL-FIT, 11.4, self.depth),
                    box(self.width-WALL-.4, CABLE_Y-4.45, CABLE_Z+3,
                        WALL+.2, 8.9, self.depth))
        for obj in (base, parts["Frame"], gauges["Plug"], gauges["Jacket"]):
            if obj.common(path).Volume > 1e-5:
                raise ValueError("Blocked keeper insertion")
        for axis, stop in [(V(-1,0,0), base), (V(1,0,0), base),
                           (V(0,-1,0), base), (V(0,1,0), base), (V(0,0,1), parts["Lid"])]:
            for distance, blocked in ((FIT-.05, False), (FIT+.05, True)):
                shifted = keeper.copy()
                shifted.translate(axis*distance)
                if (stop.common(shifted).Volume > 1e-5) != blocked:
                    raise ValueError(f"Wrong keeper clearance along {axis}")


def models():
    for c in variants():
        yield PocketCase(c.name, c.width, c.height, c.depth, c.rgb, c.window, c.offset)


def fit_plate(case, parts):
    """Crop actual Compact solids, retaining their final print orientations."""
    base = parts["Base"]
    samples = {
        "Radio": base.common(box(0, 28, 0, 7, 40.5, case.tray)),
        "GPS": base.common(box(case.width/2-16, 75, 0, 32, 17, case.depth)),
        "USB": base.common(box(case.width-9, 2, 0, 9, 17, 16)),
        "OLED": parts["Frame"].common(box(case.display_x-12, 35, case.tray, 24, 18, 12)),
        "Keeper": parts["Keeper"],
    }
    for name, shape in samples.items():
        if not shape.isValid() or len(shape.Solids) != 1:
            raise ValueError(f"Invalid fit sample {name}")
    write_plate(V3 / "fit-check.3mf", samples, offsets={
        "Radio": (90, 105), "GPS": (103, 105), "USB": (141, 105),
        "OLED": (103, 128), "Keeper": (134, 128),
    })


if __name__ == "__main__":
    parser = ArgumentParser()
    parser.add_argument("--extras", action="store_true", help="Also export fit and v2 upgrade plates")
    args = parser.parse_args()
    V3.mkdir(exist_ok=True)
    upgrade = {}
    for case in models():
        pieces = case.build(case.width-8, 2.9 if case.rgb else 2.5)
        case.check_mounts(pieces)
        target = V3 / case.name
        Part.makeCompound(list(pieces.values())).exportStep(str(target.with_suffix(".step")))
        write_plate(target.with_suffix(".3mf"), pieces, offsets={
            "Base": (48, 80), "Lid": (104, 80), "Frame": (160, 80), "Keeper": (160, 144),
        })
        if not args.extras:
            continue
        if not case.rgb:
            fit_plate(case, pieces)
            upgrade["Compact Frame"] = pieces["Frame"]
        model = "RGB" if case.rgb else "Compact"
        for key in ("Base", "Keeper"):
            upgrade[f"{model} {key}"] = pieces[key]
    if args.extras:
        write_plate(V3 / "upgrade.3mf", upgrade, offsets={
            "Compact Base": (45, 80), "RGB Base": (96, 80), "Compact Frame": (152, 80),
            "Compact Keeper": (152, 143), "RGB Keeper": (152, 161),
        })
