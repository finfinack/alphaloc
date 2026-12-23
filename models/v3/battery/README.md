# AlphaLoc RGB v3 with USB-C and battery backup

The **56 × 96 × 39.5 mm** shell measures **57.8 mm across the switch guards**.
Both battery sizes have a slide switch on the left, a centred 1.5-inch
window, an angled USB-C cable and a captive keeper. The GPS patch sits
to the left and the Wi-Fi/BLE strip sits above the USB plug.

**Already have the slide switch version?** Reprint only the base for the
screwless S3 mount and switch retaining lip. If upgrading from a battery
case without the switch, also print the display frame. Reuse the lid and
USB keeper in either case.

![Battery and switch installation with sections through the saddle and display frame](layout.png)

## Choose one plate

Measure the complete insulated pack, including its protection board, end
caps and wrap. Check where the leads emerge. The two bases have different
saddle radii and end stops. Both plates include the same new frame and
lid and the standard RGB keeper.

| Nominal pack body | Print at 100% | Assembled case |
|---|---|---|
| Ø18.4 × 65 mm, measured size | [65 mm plate](rgb-battery-65.3mf) | [STEP](rgb-battery-65.step) |
| Ø19 × 69 mm allowance | [69 mm plate](rgb-battery.3mf) | [STEP](rgb-battery.step) |

Both plates include the same [thicker lid tabs](../README.md#reprint-only-the-lid).
Print just the lid group to upgrade an existing 56 mm battery case.
The left tabs have clearance for the frame socket, Wi-Fi lead and GPS guide.
To check tie fit separately, run `battery.py --extras` to generate
`saddle-test.3mf` from the 69 mm base. Both sizes use the same curved
3.6 × 1.5 mm through-hole. Try a 2.5 × 1 mm nylon tie and an inert cylinder.
Keep supports out of the passage. Check for sag across the opening, sharp
edges and cracks. Each saddle has a 19.2 × 12 mm footprint with a 1.2 mm
floor under the tunnel. Two braced stops leave a 4 mm lead exit.

## Power and wiring

Use a **protected, factory-wired 1S 3.7 V Li-ion pack** rated for 4.2 V
charging, with a matching two-pin JST-PH plug. Verify polarity against the
Feather and check the pack's charge-current rating before connection.
[Adafruit #1781](https://www.adafruit.com/product/1781) is an example
listed at Ø18 × 69 mm. Check the actual fit, lead length and free play.
Dimensions alone cannot establish electrical compatibility.
[Avoid loose 18650 cells](https://www.cpsc.gov/Newsroom/News-Releases/2021/CPSC-Issues-Consumer-Safety-Warning-Serious-Injury-or-Death-Can-Occur-if-Lithium-Ion-Battery-Cells-Are-Separated-from-Battery-Packs-and-Used-to-Power-Devices).

| Source | Connection on the Feather ESP32-S3 #5885 |
|---|---|
| External power bank | UGREEN angled cable into USB-C |
| Internal backup | Protected pack into the battery JST jack |

The [S3 power circuit](https://learn.adafruit.com/adafruit-esp32-s3-feather/power-management)
uses USB when available, charges the connected pack and switches to the pack
when USB power disappears. Keep both connections separate. Leave the GPS
and OLED on the regulated 3V rail as shown on pages 3–4 of the
[v3 guide](../AlphaLoc-assembly.pdf). Disconnect **both** power sources
before soldering or servicing. Removing USB alone leaves the unit running
if the switch is on.

### Left side power switch

| Slider position | Contact between Feather EN and GND | Result |
|---|---|---|
| I toward GPS | Open | Runs from USB or the internal pack |
| O toward USB | Closed | Main 3.3 V rail off, USB charging still available |

Use the [Feather header pin labelled EN](https://learn.adafruit.com/adafruit-esp32-s3-feather/pinouts)
between BAT and USB. It controls the regulator. RST is a different pin.
The switch leaves the battery and USB power circuits connected. Expect
some standby drain in O.

1. With the switch disconnected, orient it as installed. Use a multimeter
   in continuity mode to find the pair that closes only at O and opens at I.
   On a typical three-pin slide switch this is the centre and one outer
   terminal. Verify which outer terminal works before soldering.
2. With the battery and USB unplugged, wire that pair to EN and GND,
   one wire per pin. Leave the third terminal unconnected. Insulate each
   joint and the unused terminal individually. Keep all three clear of
   the GPS board. Never wire the switch across BAT and GND.
3. Check fit before applying power. The body is 8.5 × 3.9 × 4 mm with a
   4 mm slider and 5 mm straight terminals. The 6.4 × 5 mm opening assumes
   the slider occupies at most 5.4 × 2.8 mm across both positions. Verify
   full travel. The model allows 6.7 mm across the insulated pin row and
   1.8 mm thickness, with just 0.3 mm to the board envelope. Stop if the
   frame presses on a joint or the terminals touch the board.

## Assembly changes for this case

Both battery lengths use the [screwless S3 mount](../README.md#screwless-s3-mount).
To replace a matching v3 base with S3 screw holes, keep the lid, switch
frame and keeper. The RGB display still needs its four spacer screws.

1. Dry-fit everything unpowered with a dummy pack. Feed both ties through
   the saddles from the board side before installing the electronics. Leave
   the tails projecting up along the right wall. Keep the locks inboard.
2. Keep the pack and bank disconnected. Fit the USB plug to the Feather
   first. Lower both onto the four short pins. Press the S3 edges until
   all four hooks engage. Keep the JST lead and ties outside the hooks.
   If the battery jack is hard to reach, prefit a short,
   polarity-checked JST-PH extension. Space above the USB boot for an inline
   connection is 22 × 8 × 6 mm. Check the actual connectors and wire bends.
   Slide the keeper down its rails with the semicircle over the cable.
3. Hold the switch about 1.2 mm above the left shelf, pins facing inward.
   Slide the lever through the wall from inside, then lower the body
   between the wall and the 0.75 mm lip shown in orange. The lip is part
   of the base. It stops inward sliding while the frame is off. Keep the
   case face up until the frame prevents lifting. Check that the insulated
   pins clear the lip, then route the wires through the frame relief into
   the central opening. To remove the switch, lift the frame and raise the
   switch body clear of the lip before moving it inward.
4. Slide the Wi-Fi strip into the short wall pocket with its liner on,
   solder inward and feed to the left. The closed lid rib limits lift to
   0.7 mm. Seat the optional GPS patch in the offset cradle, ceramic toward
   the sky. Route both coax leads clear of the ties and lid hooks.
5. Lower the disconnected pack with the wires toward USB. Run the pair
   between the two braced stops, over the USB boot and around the left
   frame post to the JST jack. Keep slack away from the keeper and pins.
   The illustration shows the route schematically. Stop if wires would
   kink or rub or if the pack can slide, rock or bear against a screw.
6. Snug both ties by hand without denting the wrap. Place each head on the
   upper shoulder facing the boards. The model allows a 4.2 × 4.8 × 4 mm
   head there, with 0.5 mm to the frame. A head on top of the pack will
   obstruct the frame. Check clearance with the actual display screws and
   leads before closing. The frame should seat without force.
7. Check both switch positions with the frame in place. With wiring
   complete, set O, connect the pack and verify the display stays off.
   Slide to I and confirm startup.
   Connect the bank, then unplug **at the bank** while GPS, display and
   radios are active. Check uptime for resets. Repeat with the actual bank
   shutting down and with USB restored. The cable stays captive at the case
   until the lid and keeper are removed. Check GPS reception and BLE range
   again with the case closed. Supervise charging and use.

## Verification

Run [battery.py](../../battery.py) with the [FreeCAD setup](../../README.md#rebuild).
The generator checks the printed solids and meshes, component clearances,
pack and switch insertion, switch retention, tie paths, antenna insertion
and keeper travel. The parts
in the STEP files are the printable parts only. The electronics, pack,
wires and ties in the illustration are clearance models.

Both plates and the sample sliced in Bambu Studio at 0.2 mm. Physical
strength, wire flexibility, RF performance, temperature and power-bank
handover still need bench testing.
