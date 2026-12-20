"""Printed S3 locating pins, corner catches and fit checks for the v3 cases."""
from dataclasses import dataclass

from cases import (BACK, BOARD_LENGTH, BOARD_WIDTH, BOARD_X, BOARD_Y, BOARD_Z,
                   FIT, V, box, cylinder, join, prism)
from mounts import S3_HOLES

PCB = 1.6
PEG = 1.3


def board_catch(body, edge, side, y):
    # Recess the root to lengthen the flexure while keeping the back closed.
    floor = 1.2
    x = edge-2.8 if side < 0 else edge-.2
    body = body.cut(box(x, y-.6, floor, 3, 3.4, BACK-floor))
    shoulder = BOARD_Z+PCB+FIT
    profile = [(.3, floor), (1.2, floor), (1.2, shoulder+1.3),
               (.5, shoulder+1.3), (-.45, shoulder+.35), (-.45, shoulder), (.3, shoulder)]
    arm = prism([V(edge+side*dx, y, z) for dx, z in profile], V(0, 2.2, 0))
    body = join(body, arm)
    roots = [e for e in body.Edges if abs(e.CenterOfMass.z-floor) < 1e-5
             and abs(e.CenterOfMass.y-y-1.1) < 1e-5 and abs(e.BoundBox.YLength-2.2) < 1e-5
             and abs(e.CenterOfMass.x-edge) < 1.3]
    if len(roots) != 2:
        raise ValueError("Missing S3 catch roots")
    return body.makeFillet(.35, roots)


@dataclass(frozen=True)
class FeatherMount:
    cx: float = BOARD_X
    start: float = BOARD_Y

    @property
    def holes(self):
        # The USB pair is larger than the asymmetric GPS-end pair.
        return [(x+self.cx-BOARD_X, y+self.start-BOARD_Y, 2.5 if y < BOARD_Y+10 else 2.2)
                for x, y in S3_HOLES]

    def catches(self):
        for side in (-1, 1):
            edge = self.cx + side*11.43
            for offset in (2.3, 47.1):
                yield edge, side, self.start+offset

    def mounts(self, body):
        for x, y, hole in self.holes:
            pad = cylinder(x, y, BACK, 4.6, BOARD_Z-BACK)
            if y > self.start+BOARD_LENGTH/2:
                # Clear the last solder joint while the S3 slides into place.
                pad = pad.cut(box(x-3, y-3, 0, 6, 1.6, BOARD_Z+1))
            # Keep the pad off the arm. A short tapered tip guides the hole
            # onto the full diameter without asking the pin to flex.
            pad = pad.common(box(self.cx-11.1, y-3, BACK, 22.2, 6, BOARD_Z))
            pin = cylinder(x, y, BOARD_Z, hole-.5, PEG)
            top = [e for e in pin.Edges if e.BoundBox.ZMin > BOARD_Z+PEG-.01]
            body = join(body, pad, pin.makeChamfer(.35, top))
        for edge, side, y in self.catches():
            body = board_catch(body, edge, side, y)
        return body

    def envelope(self, height):
        stack = box(self.cx-BOARD_WIDTH/2, self.start, BOARD_Z, BOARD_WIDTH,
                    BOARD_LENGTH, height)
        for x, y, hole in self.holes:
            stack = stack.cut(cylinder(x, y, BOARD_Z, hole, PCB))
        # Empty space over the corner edges between the S3 and GPS boards.
        for edge, side, y in self.catches():
            x = edge-2 if side < 0 else edge-1
            stack = stack.cut(box(x, y-.25, BOARD_Z+PCB, 3, 2.7, 4))
        return stack

    def spread_catches(self, base, stack):
        # Check each shoulder against the PCB independently. Allow for the
        # ramp moving outwards on entry, without modelling spring force.
        spread = base
        for edge, side, y in self.catches():
            x = edge-2.0 if side < 0 else edge-.6
            region = box(x, y-.1, BOARD_Z+PCB, 2.6, 2.4, 2)
            tip = base.common(region)
            spread = spread.cut(region)
            travel = .7
            x = edge-1.2-travel if side < 0 else edge+1.2
            if base.common(box(x, y, BACK, travel, 2.2, 6)).Volume > 1e-5:
                raise ValueError("Blocked S3 catch travel")
            for lift, blocked in ((FIT-.05, False), (FIT+.05, True)):
                board = stack.copy()
                board.translate(V(0, 0, lift))
                if (board.common(tip).Volume > 1e-5) != blocked:
                    raise ValueError("Unexpected S3 lift at catch")
            tip.translate(V(side*travel, 0, 0))
            spread = spread.fuse(tip)
        return spread

    def check_seating(self, base, gauges, depth, *, slide_by=0, lift_by=0):
        # Include the socket's through-hole shell tabs below the PCB.
        tabs = box(self.cx-5.5, self.start+.4, BOARD_Z-2.3, 11, 6.5+slide_by, 2.3)
        if base.common(tabs).Volume > 1e-5:
            raise ValueError("Blocked USB-C solder tabs")
        # Extend the solder envelopes back to the initial insertion position.
        for x, count in ((self.cx-10.16, 12), (self.cx+10.16, 16)):
            first = self.start + 44.45 - (count-1)*2.54
            tails = box(x-1, first-1, BOARD_Z-2.3, 2, (count-1)*2.54+2+slide_by, 2.3)
            if base.common(tails).Volume > 1e-5:
                raise ValueError("Blocked S3 solder tails")
        spread = self.spread_catches(base, gauges["Feathers"])
        names = ("Feathers", "Socket") if slide_by else ("Feathers",)
        for name in names:
            b = gauges[name].optimalBoundingBox()
            # Only Wing has a direct socket. The other stacks drop vertically
            # with the USB lead attached and the holes aligned throughout.
            if slide_by:
                approach = box(b.XMin, b.YMin+slide_by, b.ZMin+lift_by, b.XLength, b.YLength, depth)
                slide = box(b.XMin, b.YMin, b.ZMin+lift_by, b.XLength, b.YLength+slide_by, b.ZLength)
                if any(spread.common(path).Volume > 1e-5 for path in (approach, slide)):
                    raise ValueError(f"Blocked {name} slide")
            seat = box(b.XMin, b.YMin, b.ZMin, b.XLength, b.YLength, b.ZLength+lift_by if slide_by else depth)
            if name == "Feathers":
                for x, y, hole in self.holes:
                    seat = seat.cut(cylinder(x, y, BOARD_Z, hole, PCB))
            if spread.common(seat).Volume > 1e-5:
                raise ValueError(f"Blocked {name} seating")
