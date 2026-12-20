# AlphaLoc upright v3

The [assembly and wiring guide](AlphaLoc-assembly.pdf) covers both models.
Pages 5, 9 and 10 show the antenna pockets, display clips and cable keeper.
The mounts need no adhesive, shims or threaded inserts.

For the optional [RGB battery prototype](battery/README.md), use its own
plate and assembly notes. It keeps the USB cable and adds a protected
single-cell backup pack. Its 56 mm shell measures 57.8 mm across the
switch guards and uses a different lid and frame.

## Choose a plate

| Print | Contents |
|---|---|
| [Compact](compact.3mf) | 0.49-inch Waveshare OLED, 45 × 92 × 38 mm · [STEP](compact.step) |
| [RGB](rgb.3mf) | 1.5-inch Waveshare OLED, 50 × 96 × 39.5 mm · [STEP](rgb.step) |
| [Combined](combined.3mf) | Both complete cases with the v2 Bambu Studio layout and filament assignments |
| [Battery RGB, 65 mm](battery/rgb-battery-65.3mf) | Slide switch and Ø18.4 × 65 mm pack |
| [Battery RGB, 69 mm](battery/rgb-battery.3mf) | Slide switch and Ø19 × 69 mm pack allowance |

Each v3 base needs its matching v3 keeper.
The Compact keeper measures 27.7 mm along the slide direction and the RGB
keeper measures 29.2 mm. Use the shorter one with Compact.

## Reprint only the lid

All five plates include the deeper catches. Open the matching case
and print only the lid group, keeping the lettering and dot together
with the lid. In the combined project choose **RGB lid** or **Compact lid**.
Both battery lengths use the same 56 mm lid.

The two snaps on the USB cable side engage 0.9 mm into the wall instead
of 0.6 mm. The left hooks, arm thickness and 0.3 mm vertical clearance
stay the same. Existing bases and frames need no changes.

Print face down as supplied at 100%. Check that the flat shoulders under
the catches are clean. Test on the empty base first. Hook the left side
in, then press above each right tab. Gently lift the right edge without
pressing the tabs. It should stay caught until you depress both tabs
through the slots. Stop if the tabs bind or show stress marks. Repeat
with the frame installed to check for interference.

Retention force still needs a physical test.

## Check the fit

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
   spacers and four screws. Only the S3 needs screws in the base.
4. Test the round portion of the disconnected cable in the lower groove.
   Slide the wide flange into both L-shaped guides, narrow side out and
   semicircle down. The 5.4 mm bore guides the jacket. Secure a slack loop
   separately to protect the port from pulls.

Dry-fit the complete assembly to check
the actual plug, bend radius, solder tails, header height and lid closure.
CAD checks and slicer previews cannot establish grip or durability.

## Rebuild

Run [pockets.py](../pockets.py) with the [FreeCAD setup](../README.md#rebuild).
It generates the Compact and RGB plates and STEP files. Use
[battery.py](../battery.py) for both battery cases. Add `--extras` only
if you want the fit and upgrade plates or the saddle sample.
Both scripts check interference, latch release, insertion paths, keeper travel and mesh
integrity. The Bambu Studio project and illustrated guide are separate
exports. Refresh them after changing geometry.
