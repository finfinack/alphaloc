# AlphaLoc RGB v3 with USB-C and battery backup

This case pairs a 1.5″ Waveshare RGB OLED with a USB power bank and a
protected single-cell backup pack. The switch is on the left and the pack
sits on the right. The **56 × 96 × 39.5 mm** shell measures **57.8 mm**
across the switch guards.

Use the [illustrated guide](../AlphaLoc-assembly.pdf) for parts and
wiring on pages 2–5, the cable keeper and RGB display on pages 7 and 9,
and battery installation and testing on pages 10–13. **Thread both ties
before seating the S3.**

## Choose a plate and print

Measure the complete insulated pack including protection board, end caps
and wrap. Check the lead exit and length. Choose the saddle radius and
end-stop spacing that fit your pack.

| Pack body | Complete plate | Assembled case |
|---|---|---|
| Ø18.4 × 65 mm | [65 mm plate](rgb-battery-65.3mf) | [STEP](rgb-battery-65.step) |
| Ø19 × 69 mm allowance | [69 mm plate](rgb-battery.3mf) | [STEP](rgb-battery.step) |

**Prefer plain PETG over PLA** for the hooks and snap tabs. Use the
[print settings and inspection steps](../README.md#print-and-inspect)
for the base, battery display frame, lid with both flush inlays and RGB
keeper. Print at **100%** in the supplied orientations with the appropriate
PETG profile. Start with a 0.4 mm nozzle and 0.2 mm layers.

Inspect both curved 3.6 × 1.5 mm tie passages. Keep supports out and
check for sag, sharp edges or cracks. Try two 2.5 × 1 mm nylon ties with
an inert cylinder the size of the insulated pack. Confirm both ties pass
freely and the cylinder seats evenly between the stops.

![Battery installation with the switch, lead route, tie tunnel and frame clearance](layout.png)

## Parts and power

Gather the [Feather, GPS, antennas and headers](../README.md#prepare-the-electronics),
[RGB display and four spacer screws](../README.md#rgb-display), an angled
USB-C cable, a power bank, two nylon ties, a slide switch, insulated leads
and a multimeter. The S3 uses the [four printed hooks](../README.md#screwless-s3-mount).

Use a **protected, factory-wired 1S 3.7 V Li-ion pack** rated for 4.2 V
charging with a matching two-pin JST-PH plug. Verify polarity against the
Feather and check that the pack accepts the charger’s current before
connection. [Adafruit #1781](https://www.adafruit.com/product/1781) is
listed at Ø18 × 69 mm. Check fit and free play with the actual pack.
[Avoid loose 18650 cells](https://www.cpsc.gov/Newsroom/News-Releases/2021/CPSC-Issues-Consumer-Safety-Warning-Serious-Injury-or-Death-Can-Occur-if-Lithium-Ion-Battery-Cells-Are-Separated-from-Battery-Packs-and-Used-to-Power-Devices).

Connect the bank to **USB-C** and the backup pack to the **battery JST
jack**. The [Feather power circuit](https://learn.adafruit.com/adafruit-esp32-s3-feather/power-management)
uses USB when available, charges the pack and switches to battery power
when USB disappears. Keep the GPS and display on regulated 3V.

**Disconnect USB and the pack before soldering or servicing.** The switch
controls the regulator. In O, USB can still charge the pack and there can
be standby drain.

## Wire the switch

Orient the open case with GPS up and USB down. Use the
[Feather EN pin](https://learn.adafruit.com/adafruit-esp32-s3-feather/pinouts)
between BAT and USB. Leave RST free.

| Slider position | EN to GND | Result |
|---|---|---|
| I toward GPS | Open | Runs from USB or the pack |
| O toward USB | Closed | Main 3.3 V rail off, USB charging available |

1. Check the switch against the pocket. The design assumes an
   8.5 × 3.9 × 4 mm body, 4 mm slider and 5 mm straight terminals.
   The 6.4 × 5 mm opening allows a 5.4 × 2.8 mm slider envelope across
   both positions. Verify full travel.
2. Hold the disconnected switch as installed. Use a continuity meter to
   find the pair that closes only at O and opens at I. On a three-pin
   switch, try the centre and one outer terminal. Verify the pair before
   soldering.
3. With both supplies unplugged, wire that pair to EN and GND, one wire
   per pin. **Never connect the switch across BAT and GND.** Insulate
   both joints and the unused terminal separately. The insulated row has
   6.7 × 1.8 mm of space and only 0.3 mm clearance to the board envelope.

## Assembly

Dry-fit the full assembly with the inert cylinder first. Keep both supply
leads disconnected until the mechanical and electrical checks pass.

1. **Thread the ties.** Feed each tie through its saddle from the board
   side. Leave the heads inboard and tails pointing up the right wall.
2. **Fit the controller.** Connect the Wi-Fi strip to the S3 w.FL socket.
   If the battery jack will be hard to reach, fit a short, polarity-checked
   JST-PH extension. The space above the USB boot for an inline connection
   is 22 × 8 × 6 mm. Check the connector and wire bends. Keep solder tails
   under the board at most 2.3 mm long.
3. **Seat the USB plug and S3 together.** Insert the angled plug into
   the board with the cable exiting right. Lower the S3 onto the four
   short pins and press the PCB edges evenly until all four hooks engage.
   Check the board lies flat and the leads and ties are clear. Slide the
   keeper down both rails, narrow face out and semicircle over the jacket.
4. **Seat the switch.** Hold it about 1.2 mm above the left shelf, pins
   inward. Guide the slider through the wall from inside and lower the
   body behind the 0.75 mm retaining lip. Keep the case face up until
   the frame holds the switch down. Route the wires through the frame
   relief into the centre opening. Check the insulated pins clear the lip
   and the GPS board.
5. **Fit the antennas and GPS Wing.** Slide the Wi-Fi strip into the short
   wall pocket above USB with the liner against the wall, solder inward and
   feed to the left. Fit the optional 25 × 25 × 8 mm active GPS patch into
   the offset top cradle, ceramic toward the sky. Seat the GPS Wing and
   connect the patch to u.FL. Keep coax clear of ties and lid tabs.
6. **Route the pack leads.** Once the trial fit passes, lower the
   disconnected pack with the wires toward USB. Guide them through the
   4 mm gap between the braced stops, over the USB boot and around the
   left frame post to the JST jack. Stop if the wires rub or kink, or if
   the pack can slide, rock or touch a screw.
7. **Secure the pack.** Snug both ties by hand without denting the wrap.
   Put each head on the upper shoulder facing the boards. A
   4.2 × 4.8 × 4 mm head there has 0.5 mm nominal clearance to the frame.
   A head on top of the pack blocks the frame.
8. **Fit the RGB frame.** Follow the [display wiring and mounting steps](../README.md#rgb-display).
   Point the connector toward USB. Check the screw heads, leads and
   switch terminals as the frame drops onto the four posts. It should
   seat freely. Test full switch travel again.

## First power and closing

1. Inspect polarity, insulation and clearance. Check for shorts. Upload
   `esp32s3-rgb` over USB with the pack disconnected, then unplug USB.
2. Set O and connect the pack. The display should stay off. Slide to I
   and confirm startup. Connect the power bank. With GPS, display and
   radios active, unplug **at the bank** and check uptime for resets.
   Repeat when the bank shuts itself off and when USB returns.
3. Switch to O, unplug the bank and check that the wires clear the lid.
   Engage both left hooks first, then press the right side shut. Stop if
   the lid bows. Switch on and [test GPS and camera pairing](../README.md#test-and-close)
   with the case closed. Supervise charging and use.

To open, unplug at the bank and set O. Release the right tabs with a
plastic pick and unhook the left edge. Disconnect the pack before
servicing. The cable stays captive until the keeper is out. To free the
switch, lift off the frame and raise the switch above the lip before
moving it inward.

## CAD and verification

Run [battery.py](../../battery.py) with [FreeCAD’s Python](../README.md#rebuild)
to generate both sizes. The optional `--extras` flag also produces
`saddle-test.3mf` from the 69 mm base for trying a tie with an inert
cylinder. STEP files contain the printable parts. The electronics, ties
and wire routes in the illustrations are simplified.

The CAD checks cover interference, insertion, switch retention, tie
paths and keeper travel. Check physical fit, heat, hook strength, GPS and
Bluetooth reception and power handover on the bench.
