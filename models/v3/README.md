# AlphaLoc upright v3

The [assembly and wiring guide](AlphaLoc-assembly.pdf) covers Compact and RGB.
Pages 5, 9 and 10 show the antenna pockets, display clips and cable keeper.
The mounts need no adhesive, shims or threaded inserts.
For the smaller USB-only stack, follow [Wing assembly](#wing-assembly).

For the optional [RGB battery prototype](battery/README.md), use its own
plate and assembly notes. It keeps the USB cable and adds a protected
single-cell backup pack. Its 56 mm shell measures 57.8 mm across the
switch guards and uses a different lid and frame.

## Choose a plate

| Print | Contents |
|---|---|
| [Wing](wing.3mf) | 128×32 OLED FeatherWing, direct USB-C, 39.5 × 70.5 × 38.5 mm · [STEP](wing.step) |
| [Compact](compact.3mf) | 0.49-inch Waveshare OLED, 45 × 92 × 38 mm · [STEP](compact.step) |
| [RGB](rgb.3mf) | 1.5-inch Waveshare OLED, 50 × 96 × 39.5 mm · [STEP](rgb.step) |
| [Combined](combined.3mf) | Compact and RGB with the v2 Bambu Studio layout and filament assignments |
| [Battery RGB, 65 mm](battery/rgb-battery-65.3mf) | Slide switch and Ø18.4 × 65 mm pack |
| [Battery RGB, 69 mm](battery/rgb-battery.3mf) | Slide switch and Ø19 × 69 mm pack allowance |

Wing has a direct USB-C opening. The other bases need their matching keepers.
The Compact keeper measures 27.7 mm along the slide direction and the RGB
keeper measures 29.2 mm. Use the shorter one with Compact.

## Screwless S3 mount

The four hooks grip the bottom PCB. No screws pass through the stack.
The RGB display still uses four screws in its spacers.

**Reprint only the base** to replace broken PCB hooks. Each hook tapers
from a 4.6 × 1.3 mm foot to a 2.2 × 1.05 mm arm at the catch. The longer
ramp and 0.35 mm edge overlap reduce the travel needed for insertion.
The round locating pins and lid are unchanged. Print flat and keep the
recesses clear of supports and strings. If PLA hooks cracked, try plain PETG.

For Wing, try the [mount test](wing-mount-test.3mf) at 100% with the same
settings as the base. It includes all four hooks, the pins and the USB lip,
with open sides for access. Follow Wing step 3 with the unpowered S3 alone
if the stack separates. Stop if the board bows or a hook whitens. Check
that all four hooks spring back over the edges and the PCB sits flat.
This sample checks seating and release. Use the full base for the final
USB and antenna fit checks.

For Compact, RGB and both battery sizes, fit the angled USB-C lead to the
S3 with the power bank disconnected. Keep header tails under 2.3 mm.
Lower the board and plug together, cable to the right. Align the holes
over the short pins and press the PCB edges evenly. All four corners
should sit flat with a hook over each edge. Stop if a pin binds or the
board bows. The taller posts support the display frame.

To remove the board, disconnect power and remove the lid, frame and
keeper. Ease the hooks outward with thin plastic picks, then lift the
S3 and plug together. Avoid pulling on the cable. Wing uses a different
insertion path because its USB socket goes through the end wall.

## Wing assembly

Print [wing.3mf](wing.3mf) at 100% in the supplied orientations. It
contains the screwless base and the lid with both flush inlays. If you
already have a 70.5 mm Wing base, print just the lid group for the thicker
tabs. The older 90 mm Wing uses a different lid. Inspect the small hooks
and keep their gaps clear of supports and strings. The screwless
mount still needs a physical fit test.

![Four assembly stages from the S3 and antennas to the closed Wing case](wing.png)

1. **Check the stack unpowered.** Use sockets on the S3, stacking headers
   on the Ultimate GPS and male headers on the OLED. Allow space above the
   GPS ceramic, coax plug and solder joints. The closed lid sits 31.5 mm
   above the S3 mounting pads. The measured 32 mm stack includes the lower
   pins. Assuming they project 2 mm below the S3, that leaves 1.5 mm of
   lid clearance. Check that the highest point, including buttons and solder,
   is at most 31 mm from the underside of the S3 PCB. Leave all
   buttons covered and free. **Button B grounds GPIO 6**, which AlphaLoc
   drives for the status LED. For the first fit, try the S3 alone if the
   headers separate. An assembled stack can follow the same path.
2. **Fit the two antennas.** Slide the P5445 into the left pocket with its
   backing against the wall and solder facing inward toward the USB end.
   Connect it to the S3 w.FL socket before stacking. Slide the 25 × 25 × 8 mm
   GPS patch into the top channels, ceramic toward the sky, lead through the
   centre gap. Check that the patch is a [3 V active antenna](https://learn.adafruit.com/adafruit-ultimate-gps-featherwing/antenna-options)
   compatible with the GPS Wing's u.FL input. The lid caps both pockets.
3. **Seat the S3 without the cable.** Allow at most 2.3 mm of header tail
   in the 2.6 mm gap underneath. Start about 1 mm toward the GPS end from
   the final position. Lower the board level between the four ramps until
   just above the pins. Slide it toward USB so the socket enters the
   13 × 6.5 mm opening. Align all four holes, then press gently on the
   board edges above the headers. Avoid the glass and buttons. Stop if a
   pin binds or the PCB bows. Check all four hooks have returned over
   the S3 edges and the board sits flat before testing the cable.
4. **Stack and close.** If fitting separately, install the GPS Wing,
   connect the patch, then seat the OLED evenly. Keep excess coax clear
   of the headers and latches.
   Hook the left edge first and snap the right side shut. Stop if closing
   presses the display or any button. The window follows the [OLED active
   area](https://github.com/adafruit/Adafruit-OLED-FeatherWing-PCB).
   Carry GPS end up and turn the case sideways to read the screen.
   Use the `esp32s3-oledwing` build with GPS over UART and OLED over I²C.
5. **Connect USB-C from outside.** The angled end can run along the bottom.
   The port has no internal strain relief. Secure the cable to the bag
   with a slack loop and keep the weight of the case off the plug.

The four tapered pins rise 1.3 mm above the pads. The USB pair is 2 mm in
diameter and the GPS pair is 1.7 mm. The hooks limit lift to 0.3 mm on
a 1.6 mm PCB. The headers hold the two upper boards.

To remove the S3, unplug USB and open the lid. Use thin plastic picks to
ease the hooks out just far enough to clear the edges. Hold them clear
while lifting the board level about 1.6 mm, then slide it toward GPS
to withdraw the socket. Avoid levering against the USB port or OLED.

## Check the Compact and RGB fit

Print at 100% with the same filament and settings as the cases. For the
combined project, check the X1 Carbon profile and filament mapping before
slicing. The other plates contain geometry only. Keep the channels and
flexure gaps free of support material.

1. Lower the Wi-Fi strip into the 32.5 × 1.2 mm slot with the liner against
   the wall. Face the solder inward and the cable toward USB. The working
   assumption is 32 × 14 × 0.95 mm including the liner. The slot leaves the
   feed end open above a 2 mm stop. The frame closes the pocket.
2. Slide the optional 25 × 25 × 8 mm GPS patch into the top cradle. The
   ceramic faces the sky and the lead runs down the 7 mm centre gap. The
   closed lid limits lift to 0.5 mm for the nominal patch. Check actual size
   and lead position. A smaller patch may move. Leave the pocket empty when
   using the GPS Wing's built-in antenna.
3. Check that all four Compact clips move freely. The design assumes a
   15.5 × 13 × 1.1 mm PCB with 14.4 mm wide glass. Each hook overlaps the
   PCB by 0.35 mm, leaving just 0.2 mm nominal clearance to the glass. Stop
   if the hooks touch glass, the ribbon or solder. RGB still uses the module
   spacers and four screws. Check the S3 catches before fitting the frame.
4. Test the round portion of the disconnected cable in the lower groove.
   Slide the wide flange into both L-shaped guides, narrow side out and
   semicircle down. The 5.4 mm bore guides the jacket. Secure a slack loop
   separately to protect the port from pulls.

Dry-fit the complete assembly to check
the actual plug, bend radius, solder tails, header height and lid closure.
CAD checks and slicer previews cannot establish grip or durability.

## Rebuild

Run [wing.py](../wing.py) with FreeCAD's Python to rebuild the full
Wing plate and the assembled STEP. The optional flags
`--wide-lid`, `--rail-lid` and `--flex-lid` export the thinner wide tabs,
continuous rails and tabs with backstops respectively. `--thick-lid`
exports the default lid alone under its earlier filename. Use `wing.py --extras`
to include the PCB mount test.
Run [pockets.py](../pockets.py) for the Compact and RGB plates and STEP files. Use
[battery.py](../battery.py) for both battery cases. Add `--extras` only
if you want the fit and upgrade plates or the saddle sample.
All three scripts check interference, latch release, insertion paths and mesh
integrity. Wing checks the USB-C opening. The other models check keeper travel.
The Bambu Studio project and illustrated guide are separate
exports. Refresh them after changing geometry.
