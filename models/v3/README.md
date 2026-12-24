# AlphaLoc upright v3

Choose the case that matches your display, then follow the
[illustrated assembly and wiring guide](AlphaLoc-assembly.pdf). Pages 2–5
cover printing, wiring and the bottom board. Build Wing on page 6,
Compact on pages 7–8 or RGB on pages 7 and 9. For battery backup, start
with the [battery instructions](battery/README.md) before installing any boards.

## Choose a plate

| Case and print file | Display | Outside dimensions (mm) | Firmware |
|---|---|---|---|
| [Wing](wing.3mf) · [STEP](wing.step) | Adafruit OLED FeatherWing, 128 × 32 | 39.5 × 70.5 × 38.5 | `esp32s3-oledwing` |
| [Compact](compact.3mf) · [STEP](compact.step) | Waveshare 0.49″, 64 × 32 | 45 × 92 × 38 | `esp32s3-compact` |
| [RGB](rgb.3mf) · [STEP](rgb.step) | Waveshare 1.5″ RGB, 128 × 128 | 50 × 96 × 39.5 | `esp32s3-rgb` |
| Battery RGB · [65 mm](battery/rgb-battery-65.3mf) · [69 mm](battery/rgb-battery.3mf) | Same RGB display, protected backup pack | 56 × 96 × 39.5, 57.8 across the switch guards | `esp32s3-rgb` |

Wing has a direct USB-C opening and two printed parts, the base and lid.
The other plates include a display frame and a sliding cable keeper.
Keep each set together. The Compact keeper is 27.7 mm long and the RGB
keeper is 29.2 mm long. Both battery cases use the RGB keeper.

## Print and inspect

1. **Prefer plain PETG over PLA** for the case, especially the flexible
   hooks and lid tabs. PETG has [good toughness and layer adhesion](https://help.prusa3d.com/article/petg_2059).
   Select a profile for your filament, printer and build surface. The individual
   plates contain geometry only. The [combined Bambu Studio project](combined.3mf)
   contains Compact and RGB with X1 Carbon settings and **PLA assignments**.
   Change every used filament to the matching PETG profile before slicing.
2. Print the complete plate at **100%** in the supplied orientations.
   Start with a 0.4 mm nozzle and 0.2 mm layers. Keep the base flat and
   the lid face down. Keep the 0.6 mm lettering and dot grouped with the
   lid even for a single-colour print.
3. Inspect the sliced layers and printed parts. Clear strings and support
   material from the hooks, pins, antenna channels, keeper rails and any
   tie tunnels. Check that each hook has room to move and no cracks at
   its foot. Dry-fit the hardware with all power disconnected.

## Prepare the electronics

Use the [Feather ESP32-S3 #5885](https://www.adafruit.com/product/5885),
[Ultimate GPS FeatherWing #3133](https://learn.adafruit.com/adafruit-ultimate-gps-featherwing/pinouts),
[Wi-Fi/BLE strip #5445](https://www.adafruit.com/product/5445), matching
headers, one display and a USB-C data cable. Use a USB power bank for
portable operation. The optional GPS pocket takes a **25 × 25 × 8 mm**
[3 V active patch with u.FL](https://learn.adafruit.com/adafruit-ultimate-gps-featherwing/antenna-options).
Leave it empty to use the GPS Wing’s built-in antenna.

- Solder female sockets to the S3. Use stacking headers on the GPS board
  for Wing, or male pins and low-profile S3 sockets for Compact and RGB.
  Match the 12- and 16-pin rows and check 3V and GND. The factory jumpers
  connect GPS TX to S3 RX (GPIO 38) and GPS RX to S3 TX (GPIO 39).
  No extra UART jumpers are needed.
- Follow pages 3–4 of the guide for display wiring. Use regulated 3V and
  GND. Insulate the joints and leave enough wire to lift the display frame.
  Check for shorts before connecting power.
- For all steps, look into the open case with **GPS at the top and USB at
  the bottom**. The narrow Wi-Fi connector is w.FL on the S3. The external
  GPS connector is u.FL on the GPS board.

## Screwless S3 mount

Four short pins locate the bottom board. Four tapered hooks hold its edges.
Each hook has a 4.6 × 1.3 mm foot, a 2.2 × 1.05 mm arm and 0.35 mm of
overlap. The pins rise 1.3 mm above the pads. The USB pair is Ø2 mm and
the GPS pair is Ø1.7 mm. No screws pass through the stack.

Keep header tails at most **2.3 mm** long under the S3. Follow the insertion
path for your case below. Press evenly on the bare PCB edges near the
corners. Stop if a pin binds, the board bows or a hook turns white.
Check that all four holes are centred on the pins, all four corners rest on
the pads and each hook has sprung back over the edge. The design allows
0.3 mm of lift for a 1.6 mm PCB.

## Wing assembly

![Wing assembly from the S3 to the closed case, with a section through the USB corner hook](wing.png)

1. **Measure the stack.** With all three boards fitted together, measure
   from the underside of the S3 PCB to the highest button, solder joint
   or component. Aim for at most 31 mm. The lid is 31.5 mm above the pads.
   Check the GPS ceramic and coax plug have space under the OLED. Separate
   the boards for installation if the headers allow it.
2. **Fit the antennas.** Slide the Wi-Fi strip into the left pocket with
   the liner against the wall, solder inward and feed toward USB. Connect
   it to the S3 before stacking. Slide the optional GPS patch into the top
   channels with the ceramic facing the sky and lead in the centre gap.
3. **Seat the S3 with USB unplugged.** Start about 1 mm toward GPS from
   the final position. Lower the board level between the ramps to just
   above the pins. Slide it toward USB so the socket enters the 13 × 6.5 mm
   opening. Align the holes and seat the board as described above.
4. **Stack the boards.** Fit the GPS Wing, attach the patch lead if used,
   then seat the OLED evenly on the headers. Keep coax clear of the lid
   tabs. Leave all buttons free. **Never press button B** because it grounds
   GPIO 6, which drives the status LED. The display uses I²C through the
   headers.
5. **Connect USB-C from outside** for the [bench test](#test-and-close).
   The socket has no internal strain relief. Secure a slack loop to the
   bag so the cable carries no case weight. Carry the GPS end up and turn
   the case sideways to read the display.

## Compact and RGB assembly

For battery RGB, follow the [battery sequence](battery/README.md#assembly)
for the ties, switch, antennas and pack. Use the RGB display step below.

1. **Fit the antennas.** Slide the Wi-Fi strip into the left 32.5 × 1.2 mm
   slot with the liner against the wall, solder inward and feed toward
   USB. Check the strip against the assumed 32 × 14 × 0.95 mm size with
   liner. Connect it to the S3. Slide the optional GPS patch into the top
   cradle, ceramic toward the sky and lead down the 7 mm centre gap.
   Check for movement. The lid allows 0.5 mm of lift for the nominal patch.
2. **Fit the angled USB-C cable.** With the far end disconnected, plug
   it into the S3. Check the plug and bend against the case. The design
   assumes a UGREEN US334 / 70643. Lower the board and plug together,
   cable to the right. Seat the [S3](#screwless-s3-mount) and fit the GPS
   Wing. Connect the optional patch.
3. **Capture the cable.** Rest the round jacket in the lower groove. Slide
   the keeper’s wide flange down both L-shaped guides with the narrow
   face outward and semicircle down. The 5.4 mm bore should guide the
   jacket without crushing it. Secure a slack loop outside the case.
4. **Mount the display on its frame** using the matching instructions below.
   Route the leads through the opening, away from the antenna guides,
   posts and lid hooks. Lower the frame onto all four tall posts with the
   stops facing the lid. It should sit flat without screws.

### Compact display

Wire the [SSD1315](https://www.waveshare.com/wiki/0.49inch_OLED_Module)
to 3V, GND, SDA (GPIO 3) and SCL (GPIO 4). Pass the rear socket through
the centre slot with the flex toward USB. Support the frame and ease
the four clips over the bare PCB edges. Check the 15.5 × 13 × 1.1 mm
board sits on both ledges. The hooks leave only 0.2 mm to the nominal
14.4 mm glass. Stop if a hook touches glass, flex or solder.

### RGB display

Set the [SSD1351](https://www.waveshare.com/wiki/1.5inch_RGB_OLED_Module)
to four-wire SPI (`BS0 = 0`). Connect VCC to 3V, GND to GND, DIN to MO
(GPIO 35), CLK or SCL to SCK (36), CS to 10, DC to 11 and display RST
to 12. Leave the Feather RST pin free.

Point the connector and the open end of the frame toward USB. Drive four
screws from the back into the module spacers. Try M2 × 4 mm only if the
thread and depth match. Use heads no larger than Ø3.8 × 1.7 mm. The
offset hole pattern centres the active display.

## Test and close

1. Inspect the wiring and connect a USB data cable. From the repository
   root run `pio run -e esp32s3-oledwing -t upload`, substituting the
   [firmware name for your case](#choose-a-plate). Check the display and
   get a GPS fix outdoors. Follow the [camera pairing steps](../../README.md#2-pairing-with-camera).
2. Disconnect power before handling the boards. Tuck leads clear of the
   snaps. Engage both left hooks first and press the right edge until both
   tabs seat. Stop if the lid bows or touches the screen or buttons.
3. Test again with the lid shut. Confirm the power bank stays awake when
   idle and check the location and time on an outdoor photo. Keep the
   case dry. Fit, hook durability and reception depend on the physical build.

To open, unplug USB and release both right tabs through the slots with
a plastic pick. Hold the frame down, lift the right edge and unhook the
left. Disconnect any battery before servicing. Lift out the frame and
keeper if fitted. Ease the four S3 hooks just clear with thin plastic
picks. On Compact and RGB, lift the S3 and plug together. On Wing, lift
level about 1.6 mm to clear the pins, then slide toward GPS to free the
socket. Avoid pulling the cable or levering against the display or port.

## Rebuild

The print files are ready to slice. To generate the plates and assembled
STEP files from source, run [wing.py](../wing.py), [pockets.py](../pockets.py)
for Compact and RGB, or [battery.py](../battery.py) with FreeCAD’s Python
from `models/`. The scripts check interference, insertion paths, latch
clearance and mesh integrity. The Bambu project and illustrations are
separate exports.

For an optional Wing seating test, `wing.py --extras` generates
`wing-mount-test.3mf`. Print it at the same scale and settings as the
base and try step 3 with the unpowered S3. It checks seating and release.
Use the full base to check the antennas and cable.
