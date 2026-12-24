# AlphaLoc upright v4

All cases expose the Feather’s **USB-C socket at the bottom**. Connect your
angled or straight cable from outside after seating the boards. You can
unplug it with the lid closed. The cable needs a separate anchor on your bag.

![Four v4 cases and the USB fit sample with an angled plug](models.png)

## Choose a case

Each 3MF is a complete print plate. The STEP files show the printed parts
in their assembled positions. Dimensions exclude the external plug.

| Plate and assembled model | Display | Width × height × depth (mm) | PlatformIO build |
|---|---|---|---|
| [Wing](wing.3mf) · [STEP](wing.step) | OLED FeatherWing, 128 × 32 | 39.5 × 70.5 × 38.5 | `esp32s3-oledwing` |
| [Compact](compact.3mf) · [STEP](compact.step) | Waveshare 0.49″, 64 × 32 | 45 × 73 × 38 | `esp32s3-compact` |
| [RGB](rgb.3mf) · [STEP](rgb.step) | Waveshare 1.5″, 128 × 128 | 50 × 80 × 39.5 | `esp32s3-rgb` |
| [Battery RGB, 65 mm](battery/rgb-battery-65.3mf) · [STEP](battery/rgb-battery-65.step) | Same RGB screen, Ø18.4 × 65 mm pack | 56 × 88 × 39.5 | `esp32s3-rgb` |
| [Battery RGB, 69 mm](battery/rgb-battery.3mf) · [STEP](battery/rgb-battery.step) | Same RGB screen, Ø19 × 69 mm allowance | 56 × 88 × 39.5 | `esp32s3-rgb` |

The [illustrated assembly guide](AlphaLoc-assembly.pdf) covers printing,
wiring and the bottom board on pages 2–5. Use page 6 for Wing, pages 7–8
for Compact and pages 7 and 9 for RGB. For battery backup, allow **57.8 mm**
across the guards and start with the [battery instructions](battery/README.md)
and pages 10–11 before installing anything.

## Print and check the plug

- Prefer **plain PETG over PLA** for the hooks and lid tabs. Choose a
  matching [PETG profile](https://help.prusa3d.com/article/petg_2059)
  and build surface. Start with a 0.4 mm nozzle and 0.2 mm layers.
- To check the fit before printing a full case, [generate](#rebuild)
  `usb-fit.3mf` and try it with the unpowered S3 and your cable. It
  reproduces the USB wall, hooks, pins and Compact rear stops with the
  sides open. Follow [Seat the S3](#seat-the-s3) before inserting the
  plug. Check that it seats fully without pressing the board sideways.
  The 13 × 6.5 mm opening takes the socket. The angled housing stays
  outside. Allow space for the elbow and cable bend.
- Print one complete plate at **100%** in the supplied orientations.
  Keep the base flat, the lid face down and both flush 0.6 mm inlays
  grouped with the lid, including for one colour. Wing has a base and lid.
  The other cases also have a display frame.
- Inspect the sliced layers and clear strings or supports from the hooks,
  pin holes, antenna slots and tie passages. Check the feet for cracks.

## Prepare the electronics

Use an [ESP32-S3 Feather #5885](https://www.adafruit.com/product/5885),
[Ultimate GPS FeatherWing #3133](https://learn.adafruit.com/adafruit-ultimate-gps-featherwing/pinouts),
[Wi-Fi/BLE antenna #5445](https://www.adafruit.com/product/5445), headers,
one display, a USB-C data cable and a power bank. The optional GPS pocket
takes a [3 V active u.FL patch](https://learn.adafruit.com/adafruit-ultimate-gps-featherwing/antenna-options)
measuring 25 × 25 × 8 mm. Leave it empty for the built-in GPS antenna.

1. Disconnect all power. Solder sockets to the S3. For Wing, fit stacking
   headers on the GPS and male pins on the OLED. For the Waveshare
   displays, use low-profile S3 sockets and male GPS pins.
2. Match the 12- and 16-pin rows. The factory jumpers connect GPS TX
   to Feather RX (GPIO 38) and GPS RX to Feather TX (GPIO 39). Use
   regulated 3V and GND. Check the [wiring diagrams](AlphaLoc-assembly.pdf)
   on pages 3–4 before soldering. Leave slack to lift the display frame.
3. Look into the case with **GPS up and USB down**. Slide the Wi-Fi
   strip into the **right** pocket for USB-only RGB or the **left**
   pocket for Wing, Compact and battery RGB. Keep the liner against
   the wall, solder inward and feed toward USB. Connect it to w.FL on
   the S3 before stacking. The slot assumes a 32 × 14 × 0.95 mm strip.
4. Fit the optional GPS patch into the top guides with the ceramic
   facing the sky. Route the lead down the centre gap. Connect it to
   u.FL when the GPS Wing is seated.

## Seat the S3

**Leave USB unplugged.** For battery RGB, thread the ties first. Keep
header tails at most 2.3 mm long under the PCB.

Compact, RGB and both battery bases have two low blocks behind the S3.
They limit movement toward GPS when you plug in USB. The nominal gap
behind a 50.8 mm board is 0.3 mm. Keep the GPS lead in the 7 mm channel
between the blocks, clear of the PCB edge.

![Compact base with both rear stops highlighted and the GPS cable gap marked](stops.png)

1. Start about 1.15 mm toward GPS from the final position. Lower the
   board level between the four ramps until about 1.6 mm above the pads,
   high enough to clear the pins and rear stops.
2. Slide toward USB until the socket enters the end opening. Centre
   all four holes over the short pins. Press evenly on the bare PCB
   edges near the corners. Stop if a pin binds, a hook whitens or the
   board bows.
3. Check all corners rest on the pads and all four hooks have sprung
   back over the edges. Each hook has a 4.6 × 1.3 mm foot and 0.35 mm
   of overlap. No screws pass through the board stack.
4. Seat the GPS board evenly in both header rows. Keep the coax clear
   of the headers, frame posts and lid tabs.

## Wing assembly

![Wing assembly and section through the USB corner](wing.png)

Measure the stack before seating it. Allow up to **31 mm** from the
underside of the S3 PCB to the highest component or button. The lid
sits 31.5 mm above the pads. Check space above the GPS ceramic and coax
plug. Fit the SSD1306 OLED Wing on the GPS stacking headers after
connecting the antennas. It uses I²C through the headers.

Keep all buttons free. **Never press button B while powered.** It grounds
GPIO 6, which drives the status LED. Carry GPS end up and turn the case
sideways to read the screen.

## Compact display

Wire the [SSD1315](https://www.waveshare.com/wiki/0.49inch_OLED_Module)
to 3V, GND, SDA (GPIO 3) and SCL (GPIO 4). Point the flex toward USB.
Pass the rear socket through the frame opening. Ease the four clips
over the bare edges of the 15.5 × 13 × 1.1 mm PCB. Check both ledges
support the board. The nominal gap to the 14.4 mm glass is only 0.2 mm.
Stop if any clip touches glass, flex or solder.

## RGB display

Set the [SSD1351](https://www.waveshare.com/wiki/1.5inch_RGB_OLED_Module)
to four-wire SPI (`BS0 = 0`). Connect VCC to 3V, GND to GND, DIN to MO
(GPIO 35), CLK or SCL to SCK (36), CS to 10, DC to 11 and display RST
to 12. Leave the Feather RST pin free.

Point the connector and the open end of the frame toward USB. Use four
screws from behind into the module spacers. Try M2 × 4 mm only if the
thread and depth match. Limit heads to Ø3.8 × 1.7 mm.

## Test and close

1. Lower the display frame, if fitted, with the stops toward the lid.
   Compact and RGB use four posts. Battery RGB uses three posts and
   the switch shelf. The frame should sit flat without pressure.
2. Check insulation, polarity and continuity. Connect USB from outside.
   From the repository root run `pio run -e esp32s3-compact -t upload`
   with the [build for your display](#choose-a-case). Check the screen
   at startup and get a GPS fix outdoors.
3. Unplug USB and set any battery switch to O. Keep wires clear of the
   tabs. Engage both left hooks first and press the right edge shut.
   Stop if the lid bows or presses on the screen or buttons.
4. Secure a slack loop to the bag so the cable carries no case weight.
   Keep the case dry. Check the bank stays awake at idle, then
   [pair the camera](../../README.md#2-pairing-with-camera) and check
   the location and time on an outdoor photo.

To open, unplug USB, set any switch to O and release the right snaps
through the side slots with a plastic pick. Hold the frame down and
lift the right edge, then unhook the left. Disconnect the pack before
servicing. Remove the frame and ease the S3 hooks outward just enough
to clear the PCB. Lift level about 1.6 mm, then slide toward GPS to free
the socket. Avoid pulling on wires or levering against the port.

## Rebuild

Run [direct.py](../direct.py) from `models/` with FreeCAD’s Python and
its Draft module available. It generates the Compact and RGB plates,
both battery variants, their STEP files and the USB fit sample. It copies
Wing’s complete plate and STEP unchanged from [v3](../v3/README.md).
The illustrations and guide are separate exports.

The generator checks solid and mesh integrity, hook travel, board and
antenna insertion, plug access and frame clearance. The plates were
test-sliced with Generic PETG on an X1 Carbon with a textured PEI plate.
Check the actual connector, printed grip, wire bends and reception on
your build.
