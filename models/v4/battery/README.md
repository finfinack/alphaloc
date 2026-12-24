# AlphaLoc RGB v4 with USB-C and battery backup

This case pairs a 1.5″ Waveshare RGB OLED with a USB power bank and a
protected single-cell backup pack. The switch is on the left and the pack
sits on the right. The **56 × 88 × 39.5 mm** shell measures **57.8 mm**
across the switch guards.

Use the [illustrated guide](../AlphaLoc-assembly.pdf) for parts and
wiring on pages 2–5, the S3 and RGB display on pages 7 and 9,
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
[print settings and inspection steps](../README.md#print-and-check-the-plug)
for the base, battery display frame and lid with both flush inlays.
Print at **100%** in the supplied orientations with the appropriate
PETG profile. Start with a 0.4 mm nozzle and 0.2 mm layers.

Inspect both curved 3.6 × 1.5 mm tie passages. Keep supports out and
check for sag, sharp edges or cracks. Try two 2.5 × 1 mm nylon ties with
an inert cylinder the size of the insulated pack. Confirm both ties pass
freely and the cylinder seats evenly between the stops.

![Battery installation with the switch, lead route, tie tunnel and frame clearance](layout.png)

## Parts and power

Gather the [Feather, GPS, antennas and headers](../README.md#prepare-the-electronics),
[RGB display and four spacer screws](../README.md#rgb-display), an external
USB-C cable, a power bank, two nylon ties, a slide switch, insulated leads
and a multimeter. The S3 uses the [four printed hooks](../README.md#seat-the-s3).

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

Dry-fit the complete case with an inert cylinder first. Unplug both
supplies. Orient the base with GPS up and the USB opening down.

1. **Thread the ties.** Feed both ties through the saddle tunnels from
   the board side. Leave the heads inboard and the tails up against the
   right wall. Keep them outside the four PCB hooks.
2. **Prepare the leads.** Check access to the side-facing battery jack
   before seating the S3. If needed, fit a short polarity-checked JST-PH
   extension with the pack disconnected. The space for the inline pair
   above the USB end of the boards is 22 × 8 × 6 mm. Confirm you can
   mate and unplug it without pulling on the wires.
3. **Seat the S3.** Connect the Wi-Fi antenna to w.FL. Leave USB
   unplugged. [Lower and slide the board](../README.md#seat-the-s3)
   so the socket enters the bottom opening. Align the holes over the
   pins and press the bare edges until all four hooks seat. Keep the
   JST lead in the left recess.
4. **Fit the switch.** Hold the body 1.2 mm above the left shelf with
   the pins inward. Guide the slider out through the wall, then lower
   the body behind the 0.75 mm lip. Keep the base face up. Route the
   insulated terminals through the frame relief into the centre opening.
5. **Install the antennas and GPS.** Slide the Wi-Fi strip into the
   left pocket below the switch, liner against the wall, solder inward
   and feed toward USB. Turn the coax inward above the front post. Seat
   the GPS Wing. Slide the optional active patch into the top cradle,
   ceramic toward the sky. Guide its lead through the centre gap to u.FL.
6. **Route the pack leads.** After the trial fit passes, lower the
   disconnected pack with its wires toward USB. Take the pair through
   the 4 mm gap between the braced stops, above the USB end of the
   board stack and down the left wall to the JST connection. Keep the
   port, lid hooks and display connector clear. Stop if the pack rocks,
   touches a screw or forces a wire against a sharp edge.
7. **Secure the pack.** Tighten the ties by hand without denting the
   wrap. Place each head on the upper shoulder facing the boards.
   A 4.2 × 4.8 × 4 mm head there leaves 0.5 mm nominal clearance to the
   frame. A head on top obstructs it.
8. **Seat the [RGB display](../README.md#rgb-display).** Point the
   connector toward USB. Align the battery frame with all three posts
   and the switch shelf. Check the wires, screws and tie heads. The
   frame should seat freely and retain the switch without limiting travel.

## First power and closing

1. Inspect polarity, insulation and clearance. Check for shorts.
   With the pack disconnected and switch at I, plug in a USB data
   cable from outside. Upload with `pio run -e esp32s3-rgb -t upload`
   from the project root. Check the screen, then unplug USB.
2. Set O and connect the pack. The screen should stay dark. Slide to I
   and confirm startup. Connect the bank with GPS, screen and radios
   active. Unplug USB and check uptime for resets. Repeat when the bank
   shuts down and when USB returns. Supervise charging and use.
3. Set O and unplug USB. Keep the wires clear, engage both left hooks
   and press the right edge shut. Stop if the lid bows. Anchor a slack
   cable loop to the bag. Switch on and [check GPS and camera pairing](../README.md#test-and-close)
   with the case closed.

To service, unplug USB and set O. Release the right tabs with a plastic
pick, lift the right edge and unhook the left. Disconnect the pack
before working on the boards. Lift out the frame and raise the switch
above the lip before sliding it inward.

The [CAD generator](../../direct.py) checks the switch, jack and pack
insertion paths, saddle tunnels, leads and frame clearances. The
illustration uses the 69 mm case and simplified electronics. Confirm
physical fit, temperature, radio reception and power handover on the bench.
