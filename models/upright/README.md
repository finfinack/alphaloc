# AlphaLoc upright enclosures

Start with the [v3 assembly and wiring guide (PDF)](v3/AlphaLoc-assembly.pdf)
and [v3 print files](v3/README.md) for Compact and RGB. Both have a continuous
radio pocket, a GPS patch cradle and captive USB keeper rails. Compact adds
OLED clips. For the deeper catches, print just the lid group from the
matching full v3 plate. The existing v2 and v3 bases still fit.

## V1 prototypes

The [original assembly guide (PDF)](v1/AlphaLoc-assembly.pdf) and the
instructions below describe v1.

First fit prototypes for the USB-powered Feather ESP32-S3 and Ultimate GPS FeatherWing.
The [preview](preview.png) shows the exported solids with dark placeholders for the displays.
The STEP files contain only the case parts, in their assembled positions. Each main 3MF
is a print layout with a base, a display frame, a sliding cable keeper and a snap lid.

| OLED | Outside W × H × D (mm) | Cable trial | Whole plate | Assembled CAD |
|---|---|---|---|---|
| Waveshare 0.49″ SSD1315 | 45 × 92 × 38 | [Compact trial](compact-cable-test.3mf) | [Compact](v1/compact.3mf) | [STEP](v1/compact.step) |
| Waveshare 1.5″ RGB SSD1351 | 50 × 96 × 42 | [RGB trial](rgb-cable-test.3mf) | [RGB](v1/rgb.3mf) | [STEP](v1/rgb.step) |

## Larger red dot and lettering

Print the [50 × 31 × 1.2 mm sample](wordmark-test.3mf) face down at 100%.
Read it from the finished side. The upper row matches the Compact replacement
lid and the lower row matches RGB. Check that the dark gap around each dot
survives the first layer. Assign the letters and dot to the same filament
if you prefer a two-colour print.

| Replacement lid only | Wordmark width | Red dot diameter |
|---|---:|---:|
| [Compact](compact-large-logo-lid.3mf) | 37 mm | 2.5 mm |
| [RGB](rgb-large-logo-lid.3mf) | 42 mm | 2.9 mm |

The [larger inlays](large-logo.png) keep 4 mm side margins and the original
0.6 mm depth. The full plates and STEP files retain the 30 mm artwork.

## Print the cable trial first

Each trial is the first 35 mm of its base, cropped to 15 mm depth, plus the
matching bottom section of the cable keeper. The Compact has 5 mm less space
to the right of the socket. Use the trial for the case you intend to build.

1. Rest the USB end of the Feather on the two narrow rails with a 0.5 mm shim.
   Use the same height under the overhanging end. Set the board's USB edge
   22 mm from the outside bottom of the case and its centre 19.5 mm from the left.
2. Plug in the UGREEN US334 / 70643 before lowering the board. The lead should
   leave to the right without bending the plug or lifting the board.
3. Lower the short keeper into its guides with the groove facing the cable.
   Check that the two halves meet without pinching the boot. If the cable
   slips, fit a compliant liner or resize the groove to the measured jacket.
   The keeper captures the cable but a loose bore gives no pull relief.
   Secure the lead to the bag with a slack loop before carrying it.

The plug and cable gauges are estimates. They allow 8 mm left and 18 mm right
of the socket centre, 17 mm below the PCB, and 9 mm thickness. The exit is
centred 11 mm above the bottom and 8 mm forward of the back. The 5.4 mm bore
is a trial for a 5 mm jacket. Check these against the actual overmould first.
If the stiff boot reaches the keeper, enlarge the bay before using it.

## Print and assemble

Start with unfilled PETG, 0.4 mm nozzle, 0.2 mm layers, and at least three
perimeters. Check the short tab ledges and slot bridges in the slicer.
The lid prints face down. Keep its three regions together. Assign graphite to
the lid, warm white (Ink) to AlphaLoc and red (Fix) to the dot inside the A.
Both lids use the [30 × 6.8 mm design system wordmark](lid-inlay-30mm.svg)
at 100% scale. The two flush inlays are 0.6 mm deep. For
one colour assign all three the same filament. The STEP has separate solids
for the lettering. Don't print those letters as loose pieces.

With the display towards you, the long axis points up and the cable exits right.

1. Bond the Wi-Fi/BLE strip vertically against the left wall in the 40 × 15 × 5 mm
   space taken from [the previous holder](../old/holder_small.3mf). Route the
   coax clear of the clips. Seat the plugged-in Feather stack on the long rails
   against the upper stops. Use thin insulating adhesive pads under clear PCB
   margins, keeping solder joints clear. Drop the full keeper down from the front.
2. Seat the 25 × 25 mm GPS patch on the split shelf above the boards. Attach
   its underside with 0.5 mm adhesive. The ceramic face points to the short
   top wall, perpendicular to the display. An 8 mm assembly leaves 4 mm of air
   above the antenna. Keep the cable in the centre relief.
3. Prepare the removable frame before fitting it. Its open or slotted end
   faces the USB cable. Leave slack in the leads and keep them out of the clips.
   - **Compact** — bond the rear PCB edges to the two raised pads, with the
     display flex towards the bottom. The rear socket goes through the slot.
     The 13.6 × 8.2 mm window is 1.5 mm above board centre.
   - **RGB** — rotate the PCB a quarter turn so the 44.5 mm edge runs vertically
     and the connector faces down. The four 2.4 mm holes on 32 × 39.5 mm centres
     take screws from the back of the frame into the display's spacers. Start
     with M2 × 4 mm only if the threads and usable depth match your revision.
     The 29.6 mm square window has 10.2 mm margins on both sides. Its centre
     is 44 mm above the bottom. The mounting pattern sits 2.775 mm left of
     the window centre to align the active pixels. The UI will need rotation.
4. Attach the frame to the base with four small thread-forming screws for
   plastic (nominal 2 × 6 mm, 1.7 mm pilot holes, 2 mm frame). Check the
   screw tips and head clearance first. The lid uses no screws.
5. Engage the thicker left hooks and press the right edge home. On the RGB
   model these hooks sit 11 mm from either end to clear the board. To open,
   depress both right tabs through their side slots and lift that edge first.
   Test the 0.6 mm engagement gently before installing electronics.

## Fit assumptions and sources

Check the actual stacked height, aerial leads, OLED connector and plug before
printing the full plate. The Feather allowance is 23 × 51 × 18 mm, starting
5 mm above the back. The Compact assumes 3.5 mm from PCB underside to glass
plus a separate socket. The RGB envelope is 37 × 44.6 × 9.6 mm including
spacers. The 90° display mounting may require a low-profile lead.

- [Compact outline](https://www.waveshare.com/img/devkit/LCD/0.49inch-OLED-Module/0.49inch-OLED-Module-details-size.jpg)
- [RGB outline](https://www.waveshare.com/img/devkit/LCD/1.5inch-RGB-OLED-Module/1.5inch-RGB-OLED-Module-details-size.jpg)
  and [manufacturer STEP](https://files.waveshare.com/upload/c/c5/1.5inch_RGB_OLED_3D_Drawing.zip)

The supplier STEP has a PCB validity warning. Its spacer centres agree
with the frame. The generator checks a conservative box independently of that
file. The four printed parts and the hardware envelopes are checked in the
closed position. These checks don't model cable routing, clip flex, the
assembly path, print shrinkage or GPS/BLE performance. This version has open
display windows and no weather seal or backpack clip.

## Rebuild

Edit the dimensions at the top of [cases.py](cases.py) and the two case
definitions at the bottom. The bundled inlay is a copy of
`design/case/lid-inlay-30mm.svg`. If the design folder is present, the
generator checks the copy against it. Refresh the copy after artwork changes.
Run with FreeCAD 1.1's Python, Part, MeshPart and Draft SVG importer.
On macOS with the standard app bundle, run from this directory.

```sh
PYTHONPATH=/Applications/FreeCAD.app/Contents/Resources/lib \
  /Applications/FreeCAD.app/Contents/Resources/bin/python cases.py
```

This replaces the two STEP files, full plates, cable trials, larger-logo
lids and wordmark sample. It checks solid
validity, interference, mesh edge pairing and volume agreement. The preview
is a separate CAD rendering. Coordinates in the source use +Y up the case,
+Z towards the glass and +X towards the cable exit.
