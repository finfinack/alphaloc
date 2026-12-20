# AlphaLoc upright v2

The [v2 assembly and wiring guide (PDF)](AlphaLoc-assembly.pdf) covers both
models. See pages 3–4 for the Feather, GPS and OLED connections and pages
7–8 for the exploded views. The OLED wiring is proposed for a future driver.

| Case | W × H × D (mm) | Reuse a printed lid | Full plate | Assembly |
|---|---|---|---|---|
| Compact | 45 × 92 × 38 | Print base and frame | [3MF](compact.3mf) | [STEP](compact.step) |
| RGB | 50 × 96 × 39.5 | Print base, frame and shorter keeper | [3MF](rgb.3mf) | [STEP](rgb.step) |

Both lid designs fit the matching variant. Full plates use the larger red dot.
Use a new base and frame together. The frame sits on four 1.8 mm locating
pins. The closed lid limits lift to 0.3 mm, leaving 1.2 mm of pin engagement.
Hold the frame when opening the case. There are no heat-set inserts.

## Check the hardware first

Print the base and keeper from the matching plate at 100% to check the
antenna, board and cable fit. Use the frame and lid to check stack height
and retention. Only the Compact display and optional GPS patch use adhesive.

![P5445 inside the left wall, with the short end of the lead shown in black](antenna.png)

1. Slide the [P5445](https://www.berrybase.at/en/wifi-antenna-with-w.fl-mhf3-ipex3-connector)
   behind the fins. Face the backing against the wall and the feed toward USB.
   The [offset joint](https://cdn-shop.adafruit.com/970x728/5445-01.jpg)
   faces into the case. Check the PCB and liner fit the 1.65 mm slot.
   The gauge allows 1.3 mm for the strip plus 4 mm for the joint in the first
   12 mm of the strip and 8 mm beyond it. The opening runs from 2.3 to 14 mm
   above the lower long edge. Route the coax inward before the corner post.
   Keep the extra lead away from the frame, headers and lid catches.
2. Check the four pads against the actual [S3 board](https://github.com/adafruit/Adafruit-Feather-ESP32-S3-PCB).
   The reference PCB is 50.8 × 22.86 mm. The USB-end holes have 17.78 mm pitch.
   The far holes differ from the [GPS Wing](https://github.com/adafruit/Adafruit-Ultimate-GPS).
   Screw down **only the S3**, then plug in the Wing. This requires separable
   headers. Trim header tails to clear the 2.6 mm gap under the S3.
3. Try two 2 × 5 mm thread-forming screws for plastic, diagonally opposite.
   The pilots are 1.7 mm wide and 4 mm deep. With a 1.6 mm PCB, a 5 mm screw
   enters 3.4 mm. Measure the actual thread length, head clearance and PCB
   thickness. Stop if a post splits, the PCB bows or a head overlaps a pad.
4. Dry-fit the complete stack. The assumed 18 mm height above the S3 underside
   leaves 0.6 mm under the Compact frame and 2.1 mm under RGB. Use low-profile
   headers. Verify the RGB display screws fit the module's own spacers.
   The CAD checks heads up to 3.8 mm wide and 1.7 mm tall. Make sure the
   plug and solder joints clear the carrier before closing.

The RGB enclosure is 2.5 mm thinner than v1. Its exterior bounding volume
falls by 6%. Compact retains its dimensions. CAD solid volume drops by about
1.9% for Compact and 5.5% for RGB. Slicer settings determine actual filament use.

## Rebuild

Use the [FreeCAD setup](../README.md#rebuild) and run [mounts.py](../mounts.py)
instead of cases.py. It writes only v2 plates and STEP files and checks solid
interference, antenna insertion, frame clearance and mesh integrity. The feed
is a clearance envelope. Physical fit, cable bending, screw grip, lid flex
and radio performance still need testing.
