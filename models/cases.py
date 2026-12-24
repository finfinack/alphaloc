"""Build AlphaLoc upright first-fit cases with FreeCAD's Python interpreter.

mm. Screen faces +Z, sky +Y, USB socket -Y, cable exit +X.
See README.md for measured vs provisional dimensions and assembly order.
"""
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from itertools import combinations
from pathlib import Path

import FreeCAD as App
import Part
from SVGPath import SvgPathParser

from plate import write_plate

V = App.Vector
OUT = Path(__file__).resolve().parent
WALL = 2.2
BACK = 2.4
FACE = 2.0
FIT = 0.30
BOARD_X = 19.5
BOARD_Y = 22
BOARD_Z = 5
BOARD_LENGTH = 51
BOARD_WIDTH = 23
STACK = 18
PATCH = 25
PATCH_HEIGHT = 8
AIR = 4
# Provisional UGREEN US334 envelope, including its rigid strain relief.
CABLE_Y = 11
CABLE_Z = 8
CABLE_BORE = 5.4
CABLE_DIAMETER = 5.0
PLUG_LEFT = 8
PLUG_RIGHT = 18
PLUG_HEIGHT = 17
PLUG_THICKNESS = 9
CLIP_Y = (31, 57)
DISPLAY_Y = 44
PAD = 0.5  # adhesive under the Feather, antenna and Compact OLED


def box(x, y, z, w, h, d):
    return Part.makeBox(w, h, d, V(x, y, z))


def cylinder(x, y, z, diameter, length):
    return Part.makeCylinder(diameter / 2, length, V(x, y, z))


def rounded(x, y, z, w, h, d, radius):
    block = box(x, y, z, w, h, d)
    return block.makeFillet(radius, [e for e in block.Edges if e.BoundBox.ZLength > d * .99])


def rim(body, z):
    edges = [e for e in body.Edges if abs(e.CenterOfMass.z - z) < 1e-6]
    return body.makeFillet(1.5, edges)


def prism(points, direction):
    return Part.Face(Part.makePolygon(points + [points[0]])).extrude(direction)


def join(body, *extra):
    return body.fuse(list(extra)).removeSplitter()


def logo(cx, y, z, width=None, dot_diameter=None):
    """Extrude the design system paths, keeping the inlay depth constant."""
    art = OUT / "lid-inlay-30mm.svg"
    source = OUT.parent / "design" / "case" / art.name
    if source.exists() and source.read_bytes() != art.read_bytes():
        raise ValueError(f"Refresh {art} from {source} before rebuilding")
    svg = ET.parse(art).getroot()
    if width is None:
        width = float(svg.attrib["width"].removesuffix("mm"))
    scale = width / float(svg.attrib["viewBox"].split()[2])
    regions = []
    for path in svg.findall("{*}path"):
        parser = SvgPathParser({"d": [path.attrib["d"]]}, "AlphaLoc")
        parser.parse()
        parser.create_faces()
        parser.doCuts()  # preserve the counters in p, a and o
        faces = [face for _, shape in parser.getShapeList() if shape for face in shape.Faces]
        for face in faces:
            face.scale(scale)
            face.translate(V(cx - width/2, y, z))
        regions.append(Part.makeCompound([f.extrude(V(0, 0, .6)) for f in faces]))
    word, dot = regions
    if dot_diameter is not None:
        centre = dot.optimalBoundingBox().Center
        dot = cylinder(centre.x, centre.y, z, dot_diameter, .6)
        if word.distToShape(dot)[0] < .4:
            raise ValueError("Leave at least 0.4 mm between the dot and the A")
    return word, dot


@dataclass(frozen=True)
class Case:
    name: str
    width: float
    height: float
    depth: float
    rgb: bool
    window: tuple
    offset: tuple

    deep_snaps = False
    display_y = DISPLAY_Y
    logo_inset = 21
    frame_start = 17
    frame_end = 74
    frame_openings = ((20, 15), (53, 15))

    @property
    def seam(self):
        return self.depth - 5

    @property
    def tray(self):
        return self.depth - 14.4  # carrier underside, 2 mm plate

    @property
    def pillars(self):
        return [(x, y) for x in (5.25, self.width - 5.25) for y in (19.5, 71)]

    @property
    def patch_x(self):
        return self.width/2

    @property
    def patch_y(self):
        return self.height - WALL - AIR - PATCH_HEIGHT

    @property
    def display_x(self):
        # Centre the active area. The rotated RGB PCB is asymmetric.
        return self.width/2 - self.offset[0]

    def clips(self):
        # The RGB board extends into the usual left hook positions.
        for y in ((11, self.height-11) if self.rgb else CLIP_Y):
            yield -1, y
        for y in CLIP_Y:
            yield 1, y

    def groove(self):
        return Part.makeCylinder(CABLE_BORE/2, 10, V(self.width-8, CABLE_Y, CABLE_Z), V(1,0,0))

    def keeper(self):
        # Slide in from the open face. The lid traps the T-shaped head.
        w = self.width
        neck = box(w-WALL-.4, CABLE_Y-4.45, CABLE_Z, WALL+.2, 8.9, self.seam-CABLE_Z)
        flange = box(w-6.5, CABLE_Y-5.7, CABLE_Z, 6.5-WALL-FIT, 11.4, self.depth-2.3-CABLE_Z)
        return join(neck, flange).cut(self.groove()).removeSplitter()

    def usb_bay(self, body):
        w, d = self.width, self.depth
        # Entry slit lets a terminated cable drop in without threading a plug.
        body = body.cut(box(w-3, CABLE_Y-4.75, CABLE_Z, 4, 9.5, d))
        bed = box(w-7, CABLE_Y-6, BACK, 7, 12, CABLE_Z-BACK)
        body = join(body, bed).cut(self.groove())
        # Guide the inner flange at both ends.
        for y in (CABLE_Y-7.6, CABLE_Y+6):
            body = join(body, box(w-6.5, y, BACK, 4.5, 1.6, self.tray-BACK))
        return body

    def shell(self):
        w, h, d = self.width, self.height, self.depth
        outer = rim(rounded(0, 0, 0, w, h, self.seam, 4.5), 0)
        body = outer.cut(rounded(WALL, WALL, BACK, w-2*WALL, h-2*WALL, d, 2.3))
        body = self.mounts(self.usb_bay(body))

        # Antenna stands perpendicular to the display. Bond its PCB underside
        # to the split shelf. Central slot clears the coax and feed point.
        for sign in (-1, 1):
            left = self.patch_x - PATCH/2 if sign < 0 else self.patch_x + 3.5
            shelf = box(left, self.patch_y-PAD-2, BACK, PATCH/2-3.5,
                        2, d/2+PATCH/2-BACK)
            body = join(body, shelf)

        for side, y in self.clips():
            x = -1 if side < 0 else w-3
            body = body.cut(box(x, y-3.45, d-15.4, 4, 6.9, 3.4))
        return body.removeSplitter()

    def mounts(self, body):
        w = self.width
        for x, y in self.pillars:
            start = WALL if x < w/2 else w-7.3
            body = join(body, box(start, y-2.4, BACK, 7.3-WALL, 4.8, self.tray-BACK))
            body = body.cut(cylinder(x, y, self.tray-6, 1.7, 7))

        # Wi-Fi antenna bonds to the left wall. 40 x 15 x 5 clear space.
        body = join(body, box(WALL, 26.5, BACK, 5, 43, 5-BACK),
                    box(WALL, 26.5, BACK, 5, 1.5, 20-BACK),
                    box(WALL, 68, BACK, 5, 1.5, 20-BACK))
        # Seat the Feather by its long margins, leaving the solder tails clear.
        for x in (BOARD_X-BOARD_WIDTH/2, BOARD_X+BOARD_WIDTH/2-3):
            body = join(body, box(x, BOARD_Y, BACK, 3, BOARD_LENGTH, BOARD_Z-PAD-BACK),
                        box(x, BOARD_Y+BOARD_LENGTH+FIT, BACK, 3, 1.4, 5))
        return body

    def carrier(self):
        w, cx, z = self.width, self.display_x, self.tray
        frame = rounded(2.7, self.frame_start, z, w-5.4, self.frame_end-self.frame_start, 2, 1.7)
        for x, y in self.pillars:
            frame = frame.cut(cylinder(x, y, z-1, 2.35, 4))
        # Local relief for the snap beams to flex inward.
        for side, y in self.clips():
            x = 2 if side < 0 else w-5.7
            frame = frame.cut(box(x, y-4.2, z-1, 3.7, 8.4, 4))
        if self.rgb:
            # Open centre and plug escape at the lower end. Four M2 standoffs.
            frame = frame.cut(box(cx-12, self.frame_start-4, z-1, 24, self.frame_end-self.frame_start-2, 4))
            for x in (cx-16, cx+16):
                for y in (self.display_y-19.75, self.display_y+19.75):
                    frame = frame.cut(cylinder(x, y, z-1, 2.4, 4))
        else:
            for y, length in self.frame_openings:
                frame = frame.cut(rounded(8, y, z-1, w-16, length, 4, 2))
            frame = frame.cut(box(cx-5.8, self.display_y-10, z-1, 11.6, 17, 4))
            for x in (cx-7.75, cx+5.8):
                frame = join(frame, box(x, self.display_y-6.5, z+2, 1.95, 13, 5.8))
        return frame.removeSplitter()

    def lid(self, logo_width=None, dot_diameter=None):
        w, h, d = self.width, self.height, self.depth
        lid = rim(rounded(0, 0, self.seam, w, h, 5, 4.5), d)
        lid = lid.cut(rounded(WALL, WALL, self.seam-1, w-2*WALL, h-2*WALL, 4, 2.3))
        ww, wh = self.window
        wx, wy = w/2, self.display_y+self.offset[1]
        lid = lid.cut(rounded(wx-ww/2, wy-wh/2, d-3, ww, wh, 4, .8))
        for y in (WALL+FIT, h-WALL-FIT-1.4):
            lid = join(lid, box(w/2-9, y, self.seam-2, 18, 1.4, 5))
        for side, y in self.clips():
            # The left hooks seat first. Only the right snaps need to flex.
            width = 1.65 if side < 0 else 1.35
            if self.deep_snaps and side > 0:
                # Build up the heel over 0.25 mm for face-down printing.
                # Keep the full 0.9 mm bearing surface square to the wall.
                catch = [(2.5, 12.05), (2.25, 12.3), (1.3, 12.3), (1.3, 13)]
            else:
                catch = [(2.5, 12.3), (1.6, 12.3), (1.6, 13)]
            profile = [(2.5, 2), *catch, (2.65, 14.9), (2.5+width, 14.9), (2.5+width, 2)]
            points = [V(x if side < 0 else w-x, y-3, d-a) for x, a in profile]
            lid = join(lid, prism(points, V(0, 6, 0)))
        lid = self.finish_latches(lid)
        word, dot = logo(w/2, h-self.logo_inset, d-.6, logo_width, dot_diameter)
        return lid.cut(word).cut(dot).removeSplitter(), word, dot

    def finish_latches(self, lid):
        w, d = self.width, self.depth
        # Radius on the loaded side of each tab root, clear of the rim.
        roots = [e for e in lid.Edges if abs(e.CenterOfMass.z-(d-FACE)) < 1e-5
                 and abs(e.Length-6) < 1e-5 and e.BoundBox.YLength > 5.99
                 and min(abs(e.CenterOfMass.x-x) for x in (4.15, w-3.85)) < 1e-5]
        if len(roots) != 4:
            raise ValueError("Expected four latch roots")
        return lid.makeFillet(1, roots)

    def envelopes(self):
        """Clearance gauges only, never included in the print."""
        w, d, c = self.width, self.depth, self.patch_x
        parts = {
            "Feathers": box(BOARD_X-BOARD_WIDTH/2, BOARD_Y, BOARD_Z, BOARD_WIDTH, BOARD_LENGTH, STACK),
            "GPS": box(c-PATCH/2, self.patch_y, d/2-PATCH/2, PATCH, PATCH_HEIGHT, PATCH),
            "WiFi": box(WALL, 28, 5, 5, 40, 15),
            "Plug": box(BOARD_X-PLUG_LEFT, BOARD_Y-PLUG_HEIGHT, CABLE_Z-PLUG_THICKNESS/2,
                        PLUG_LEFT+PLUG_RIGHT, PLUG_HEIGHT, PLUG_THICKNESS),
            "Jacket": Part.makeCylinder(CABLE_DIAMETER/2, w-BOARD_X-PLUG_RIGHT+3,
                                        V(BOARD_X+PLUG_RIGHT, CABLE_Y, CABLE_Z), V(1,0,0)),
        }
        if self.rgb:
            parts["OLED"] = box(self.display_x-18.5, self.display_y-22.3, self.tray+2.4, 37, 44.6, 9.6)
        else:
            parts["OLED"] = box(self.display_x-7.75, self.display_y-6.5, d-6.1, 15.5, 13, 3.5)
            parts["Socket"] = box(self.display_x-5, self.display_y-6, d-14, 10, 10, 7.9)
        return parts

    def build(self, logo_width=None, dot_diameter=None):
        lid, word, dot = self.lid(logo_width, dot_diameter)
        pieces = {"Base": self.shell()}
        for name, part in (("Frame", self.carrier()), ("Keeper", self.keeper())):
            if part is not None:
                pieces[name] = part
        pieces.update(Lid=lid, AlphaLoc=word, Dot=dot)
        gauges = self.envelopes()
        for name, obj in pieces.items():
            print(self.name, name, len(obj.Solids), round(obj.Volume, 1), "mm³")
            if not obj.isValid() or len(obj.Solids) != (8 if name == "AlphaLoc" else 1):
                raise ValueError(f"Invalid solid count or topology for {name}")
        errors = []
        for (a, first), (b, second) in combinations((pieces | gauges).items(), 2):
            if first.BoundBox.intersect(second.BoundBox):
                overlap = first.common(second).Volume
                if overlap > 1e-5:
                    errors.append(f"{a}/{b}: {overlap:.3f} mm³")
        if errors:
            raise ValueError("Interference: " + ", ".join(errors))
        return pieces


# In the Waveshare STEP, the mounting rows are centred at Y = 0.4 and
# the lit rectangle at Y = (-15.8 + 11.05)/2. Rotation maps -Y to +X.
RGB_OFFSET = 0.4 - (-15.8 + 11.05)/2
CASES = [
    Case("compact", 45, 92, 38, False, (13.6, 8.2), (0, 1.5)),
    Case("rgb", 50, 96, 42, True, (29.6, 29.6), (RGB_OFFSET, 0)),
]


def large_logo_lids():
    """Lid-only reprints plus a common face-down sample of both inlays."""
    words, dots = [], []
    for case in CASES:
        # Keep 4 mm side margins. The accent grows faster than the lettering.
        lid, word, dot = case.lid(case.width - 8, 2.9 if case.rgb else 2.5)
        write_plate(OUT / f"{case.name}-large-logo-lid.3mf",
                    {"Lid": lid, "AlphaLoc": word, "Dot": dot})
        shift = V((50-case.width)/2, (6 if case.rgb else 21)-(case.height-21),
                  1.2-case.depth)
        word.translate(shift)
        dot.translate(shift)
        words.append(word)
        dots.append(dot)

    tile = rounded(0, 0, 0, 50, 31, 1.2, 2)
    letters, accents = Part.makeCompound(words), Part.makeCompound(dots)
    write_plate(OUT / "wordmark-test.3mf",
                {"Lid": tile.cut(letters).cut(accents), "AlphaLoc": letters, "Dot": accents})


if __name__ == "__main__":
    large_logo_lids()
    for case in CASES:
        solids = case.build()
        Part.makeCompound(list(solids.values())).exportStep(str(OUT / (case.name + ".step")))
        write_plate(OUT / (case.name + ".3mf"), solids)
        # Crop the exact production solids so a bad fit costs little filament.
        crop = box(-1, -1, -1, case.width+2, 36, 16)
        trial = {key: solids[key].common(crop) for key in ("Base", "Keeper")}
        write_plate(OUT / (case.name + "-cable-test.3mf"), trial)
