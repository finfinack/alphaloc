# AlphaLoc

AlphaLoc is an ESP32 application that allows embedding GPS location data directly into Sony Alpha camera photos via Bluetooth Low Energy (BLE). It acts as a bridge between a standard GPS module and your Sony camera, providing real-time geolocation tagging.

## Features

- **Automatic Geotagging**: Sends GPS coordinates (latitude, longitude, time) to the camera.
- **BLE Connection**: Emulates a smartphone location provider for Sony cameras.
- **Dual Configuration**: Configurable via a Web Interface (WiFi) or BLE characteristics.
- **Status Indicators**: NeoPixel (RGB LED) feedback for Camera connection, GPS fix, Battery, and WiFi status.
- **Optional Display**: Status screen on a Waveshare 0.49" or 1.5" RGB OLED, or an Adafruit OLED FeatherWing.
- **Optional Track Log**: Records where you were and exports it as a GPX file. Off by default.
- **Low Power**: WiFi is only on for a while after power-on, and Bluetooth sleeps between radio events.

## Hardware Support

The project is set up for **PlatformIO** and currently supports:

| Board | Environment | Pinout |
|-------|-------------|--------|
| [**DFRobot Beetle ESP32-C6**](https://wiki.dfrobot.com/SKU_DFR1117_Beetle_ESP32_C6) | `esp32c6` | GPS TX: 5, GPS RX: 4, NeoPixel: 6 |
| [**Adafruit Feather ESP32-S3**](https://learn.adafruit.com/adafruit-esp32-s3-feather/overview)| `esp32s3` | GPS TX: 39, GPS RX: 38, NeoPixel: 6 |

You can easily adapt it to other ESP32 boards by modifying `platformio.ini`.

### Displays (Optional)

| Display | Environment | Wiring (Feather ESP32-S3) |
|---------|-------------|---------------------------|
| [Waveshare 0.49" OLED](https://www.waveshare.com/wiki/0.49inch_OLED_Module), 64x32, SSD1315, I2C | `esp32s3-compact` | SDA: 3, SCL: 4 |
| [Waveshare 1.5" RGB OLED](https://www.waveshare.com/wiki/1.5inch_RGB_OLED_Module), 128x128, SSD1351, SPI | `esp32s3-rgb` | DIN: 35, CLK: 36, CS: 10, DC: 11, RST: 12 |
| [Adafruit FeatherWing OLED](https://learn.adafruit.com/adafruit-oled-featherwing), 128x32, SSD1306, I2C | `esp32s3-oledwing` | SDA: 3, SCL: 4 |

Do not press button B on a stacked OLED FeatherWing: it connects the status LED
pin (6) to ground.

These builds also run without the display. Connect or remove it with the power
off; AlphaLoc looks for it once at start.

Connect VCC to 3.3 V and GND to ground. Only the OLED FeatherWing has been
tested on hardware so far.

### Parts List

The following is a parts list of what I ended up with.

- [Adafruit ESP32-S3 Feather](https://www.adafruit.com/product/5885), [Overview](https://learn.adafruit.com/adafruit-esp32-s3-feather/overview)
- [Adafruit Ultimate GPS featherwing](https://learn.adafruit.com/adafruit-ultimate-gps-featherwing)
- [SparkFun RGB LED Breakout - WS2812B](https://www.sparkfun.com/sparkfun-rgb-led-breakout-ws2812b.html)
- [Adafruit WiFi Antenna with w.FL / MHF3 / IPEX3 Connector](https://www.adafruit.com/product/5445)
    - This is optional if you don't have an ESP32 with a PCB antenna.
- Mini sliding switch (8.5mm x 3.7mm, 3 pin, slider 4mm tall)
- CR1220 coin cell for the holder on the GPS FeatherWing
    - Strongly recommended: it keeps the time and satellite data of the GPS module while AlphaLoc is off. Without it, every power-on is a cold start, which takes 35 to 60 seconds under open sky instead of a few seconds after a short break. Check that it fits your case.
- The antenna of a GY-GPS6MV2
    - The FeatherWing switches to an external antenna only if it is an active one. With a passive antenna it keeps using the built-in one.
- 18650 Battery, e.g. Panasonic NCR18650GA (3450mAh)
- Wires, electrical tape and whatnot

### Models

The [v4 upright cases](models/v4/README.md) expose USB-C at the bottom for
a straight or angled cable. Choose the [OLED FeatherWing](models/v4/README.md#wing-assembly),
0.49" Compact, 1.5" RGB or [RGB with battery backup](models/v4/battery/README.md).
See the [illustrated assembly guide](models/v4/AlphaLoc-assembly.pdf) for wiring and fit.

For a captive cable with a side exit, use [v3 Compact or RGB](models/v3/README.md).

The parts above were built with the older models, which have no display:

- [**Holder**](models/v0/holder.3mf): Holder for the batteries, ESP32, optional wifi antenna, ...
- [**Cover**](models/v0/cover.3mf): Cover with a press fit for the holder and room for the LED board.
- [**Cover Large**](models/v0/cover_large.3mf): Same as cover but taller and with room for a larger, external GPS antenna.

### Battery Life

**These are rough estimates. We haven't measured runtime on hardware yet.**
They assume a Feather ESP32-S3 with the GPS FeatherWing, default settings and
a mix of shooting and time with the camera switched off.

| Model | Power source | Estimated runtime per charge |
|-------|--------------|------------------------------|
| RGB | 2,200 mAh internal 18650 | 14–18 hours |
| RGB | 3,450 mAh internal 18650 | 22–28 hours |
| OLED Wing | 10,000 mAh USB-C power bank | 48–60 hours |
| OLED Wing | 20,000 mAh USB-C power bank | 96–120 hours |

At the default 90%, Bluetooth scanning is likely the biggest power draw while
the camera is off. Scanning stops once the camera connects. In the web interface,
lower **Advanced → Bluetooth scan duty cycle** for longer battery life or raise
it to find the camera faster when you switch it back on.

## Usage

### 1. Initial Setup

1. Connect your GPS module (e.g., GY-GPS6MV2 or an Adafruit Ultimate GPS Featherwing) to the defined TX/RX pins.

2. Flash the firmware using PlatformIO.

   ```bash
   pio run -e esp32c6 -t upload
   ```

3. Power on the device.

### 2. Pairing with Camera

1. On your Sony Alpha camera, go to **Network** -> **Bluetooth Settings**.
2. Enable **Bluetooth Function**.
3. Select **Pairing**.
4. AlphaLoc looks for the camera and pairs with it while this menu is open. Confirm on the camera if it asks.
5. Once paired, go to **Location Info. Link Set.** and enable it.
6. The camera should now show the GPS icon (solid when receiving data).

AlphaLoc pairs with the first camera at any time. To pair **another** camera, or
the same one again after deleting AlphaLoc on it, hold the
[button](#5-buttons) for 3 seconds, or switch AlphaLoc off and on, and pair
within the [configuration window](#6-configuration) (5 minutes by default).
At other times it only connects to paired cameras, so that nobody nearby can pose
as a camera and receive your location.

### 3. LED Status Codes

The NeoPixel LED provides a visual "heartbeat" every 5 seconds. It flashes multiple colors in sequence to report the status of different subsystems:

**Sequence:** [Camera Status] -> [GPS Status] -> [Battery Status] -> [WiFi Status] -> [Sleep]. A status that does not apply is skipped, so there are 2 to 4 flashes.

1.  **First Flash: Camera Connection**
    *   🟢 **Green**: Connected to camera, bonded, and the camera receives locations.
    *   🩵 **Cyan**: Connected, bonded and ready, but no location was sent recently, for example because there is no GPS fix yet.
    *   🟡 **Yellow**: Connected and bonded, but the camera does not accept locations. Normal for a few seconds after connecting. If it stays yellow, check that **Location Info. Link Set.** is on and that no phone is sending locations to the camera.
    *   🔵 **Blue**: Connected to camera but not bonded yet.
    *   🔴 **Red**: Not connected.
2.  **Second Flash: GPS Fix**
    *   🟢 **Green**: Good GPS fix.
    *   🟡 **Yellow**: Weak GPS fix (HDOP above 5 or fewer than 4 satellites). It is still sent, but can be off by tens of meters or more. Also: no fix right now, but the last position is still sent (up to **Max GPS Age**).
    *   🟣 **Violet**: *Fake* GPS fix (injected when `ALPHALOC_FAKE_GPS=1`).
    *   🔴 **Red**: No position to send. The web page shows `no lock` with satellite counts while the receiver searches. If more than 5 seconds pass without a GPS sentence with a valid checksum, it shows `no data from GPS module`. Check the wiring and baud rate.
3.  **Third Flash: Battery Level (Optional)**
    *   Skipped without a battery monitor (such as on the ESP32-C6) or a valid reading.
    *   🟢 **Green**: > 50%
    *   🟡 **Yellow**: > 30%
    *   🔴 **Red**: <= 30%
4.  **Fourth Flash: WiFi/Config (Optional)**
    *   🔵 **Blue**: Web server is active.
    *   Skipped once the "Config Window" (first 5 minutes, or after a long button press) is over and WiFi is off.

**Example**:
*   🔴-🔴-🟢-🔵: No camera, no GPS, battery good, config mode active (just turned on).
*   🔵-🟢-🟡: Camera connected (not bonded yet), GPS fixed, battery medium, normal operation (config closed).
*   🟢-🟢-🔴: Camera receives locations, GPS fixed, battery low, normal operation (config closed).
*   🟢-🟡-🟢: Camera receives locations, GPS weak or lost and the last position still sent, battery good, normal operation (config closed).
*   🔵-🟣-🟢: Camera connected (not bonded yet), fake GPS fixed, battery good, normal operation (config closed).

### 4. Display

With a display, each line shows a label and its status:

| Line | Meaning |
|------|---------|
| `CAM` | `OK`: receives locations. `IDLE`: accepts locations, but none was sent recently. `WAIT`: bonded, but does not accept locations. `PAIR`: connected, not bonded. `OFF`: not connected. |
| `GPS` | `OK`, `WEAK` or `NONE`, as for the LED. `HOLD`: no fix, but the last position is still sent. `FAKE` with `ALPHALOC_FAKE_GPS=1`. |
| `SAT` | Satellites in use. Without a fix, two numbers show the search: `3/11` means that 3 of the 11 satellites in the sky are received well (9 at most is shown). A fix needs at least 4. If the first number stays at 0, move to a place with a better view of the sky. |
| `AGE` | Time since the last fix, in seconds (`S`) or minutes (`M`). On the 1.5" display, the dot is red once the position is too old to be sent (**Max GPS Age**). |
| `BAT` | Battery level, `USB` on USB power with a full battery or none, or `--` without a reading. |
| `WIFI` | `ON` while the settings can be changed. While WiFi is on, the 1.5" display and the OLED FeatherWing also show the address of the web page and, if the page needs it, the generated hotspot password (`PASS`). |

The 0.49" display has room for four lines. It shows `AGE` instead of `SAT` while
there is no fix but a last position, and `WIFI` instead of `BAT` while WiFi is on. The OLED
FeatherWing shows the address, taking turns with the password, instead of `BAT`
while WiFi is connected or the hotspot is on.

The display goes off 30 seconds after the last status change of the camera, GPS or
WiFi (**Display timeout**, see [Configuration](#6-configuration)). The next change or
a [button](#5-buttons) switches it on again. If it stays on longer, it gets dim
after one minute.
A dark display means that nothing changed; the LED still shows the status. The
display stays on while WiFi is on. The picture moves by a few pixels over time to
limit burn-in.

If the display stops responding, AlphaLoc sets it up again every 10 seconds until
it works. The 1.5" display cannot report faults. It is only set up again when it
switches on.

### 5. Buttons

| Press | Effect |
|-------|--------|
| Short | Switches the display on, or makes it bright again. |
| 3 seconds | Opens the configuration window. If the page has kept WiFi on, it reopens pairing. |

This works with the BOOT button of both boards and with button A of the OLED
FeatherWing. Do not hold BOOT while switching on or resetting, because the board
then waits for new firmware instead of starting. The other FeatherWing buttons do
nothing; button B shares its pin with the LED.

### 6. Configuration

> **⚠️ SECURITY WARNING**: The BLE configuration service is **DISABLED by default** for security reasons. When enabled, it allows **UNAUTHENTICATED access** to the device settings during the config window. Passwords can be replaced but not read. Only enable it (`ALPHALOC_BLE_CONFIG=1`) in trusted environments or for initial setup, then rebuild with it disabled.

AlphaLoc opens a **Configuration Window** (default 5 minutes) when you power it on, press RESET, wake it with BOOT, or restart it from the web interface. After a crash, watchdog reset, or brown-out, the window stays closed. You can open it by holding a [button](#5-buttons) for 3 seconds.

During the window, you can change settings via WiFi (if `ALPHALOC_WIFI_WEB=1`) or BLE (if `ALPHALOC_BLE_CONFIG=1`), and pair more cameras. Any device nearby that poses as a Sony camera can pair too, so keep the window short.

A visible browser tab keeps WiFi on after the window closes. Pairing ends on time. To pair another camera while the page is open, hold the button for 3 seconds again. The new pairing window lasts for the configured time, subject to the one-hour limit on the whole WiFi session.

BLE configuration uses a separate connection from the camera. After a config
client disconnects, AlphaLoc advertises again while the configuration window
remains open.

#### Configuration Parameters

| Parameter | Description | Default |
|-----------|-------------|---------|
| **Camera Name Prefix** | Filter which new cameras to connect to. Cameras that are already paired always connect. A camera that sends no name does not match. Empty removes the name filter. | (Empty) |
| **Camera MAC Prefix** | Connect only to cameras whose MAC address starts with this, such as `AA:BB:CC` or `aabbcc`. Applies to paired cameras too. Empty matches any. | (Empty) |
| **Time Zone** | Your time zone. Daylight saving is applied automatically. Choose "Manual offsets" to use the two values below instead. | Central Europe |
| **TZ Offset** | Timezone offset in minutes (e.g., `60` for UTC+1). Only used with manual offsets. | `60` |
| **DST Offset** | Daylight Savings Time offset in minutes. Only used with manual offsets. | `0` |
| **WiFi SSID/Pass** | Network name and password on the web page. Credentials for connecting to your home WiFi. Without a network, the hotspot starts right away. | (Empty) |
| **AP SSID/Pass** | Hotspot name and password on the web page. Credentials for the hotspot created by AlphaLoc. | `AlphaLoc` / generated per device |
| **Max GPS Age** | How long (seconds) to reuse old coordinates if GPS signal is lost, 15 to 3600. A longer time keeps a rough location where there is no signal, but it can be further off. | `300` |
| **Send Interval** | How often (seconds) the location is sent to the camera, 1 to 60. Web interface only. | `5` |
| **Config Window** | How long (seconds) settings can be changed and more cameras paired after power-on or a long button press, 60 to 3600. WiFi stays on during this time, so a long window uses more battery. Web interface only. | `300` |
| **Display timeout** | Seconds after the last status change before the display turns off, up to 3600. `0` keeps it on, which can cause burn-in. Applies without a restart. Web interface only, in builds with a display. | `30` |
| **Record Positions** | Switches the [track log](#7-track-log) on. Needs a hotspot password. Web interface only. | Off |
| **Delete Positions After** | How long (days) the track log keeps positions, 1 to 90. Web interface only. | `7` |

Network and hotspot names can each use up to 32 bytes. Some characters, such
as ü, use more than one byte. Leaving a name blank keeps the existing name.
Clearing a camera prefix removes that filter. The page hides saved passwords.
An empty password field keeps the current password, and the checkbox below it
removes it.

The page follows the light or dark mode of your phone or computer. The status
refreshes every three seconds and shows uptime and the most recent reset reason.
The boards report both power-on and a press of RESET the same way. An automatic
startup retry appears as a software restart.

The last position links to OpenStreetMap, which receives the position only when
you open the link. After saving, the page offers a restart, which WiFi and config
window changes need. Anyone who can open the page can also restart the device.

Open the page by its IP address. Other names are refused, so that other websites
cannot reach it through your browser.

When updating from a version without the time zone setting, saved TZ and DST
offsets other than `60`/`60` (the old default) are kept as manual offsets.
Select your time zone once to get automatic daylight saving.

#### Method A: WiFi Web Interface

If a WiFi network is set, AlphaLoc tries to connect to it as a client and gets
its IP address via DHCP. No network is set by default. Earlier versions used
`WiFi` / `changeme`; devices still using that switch to no network, unless the
build sets `ALPHALOC_DEFAULT_WIFI_SSID`.

Without a configured network, AlphaLoc starts its hotspot immediately.
Otherwise it waits about 15 seconds for an IP address at startup or after losing
the connection. If no address arrives, it starts its hotspot and keeps it on
until WiFi switches off.

- **SSID**: `AlphaLoc`
- **Password**: generated on first boot, see below
- **IP**: `192.168.4.1` (direct link to webserver: http://192.168.4.1/)

The generated password is printed on the serial console each time WiFi starts.
Connect USB
and run `pio device monitor` to read it, then set your own in the web page. The
1.5" display and the OLED FeatherWing show it too, until you set your own. Anyone
who can see the display can read it. To
skip this step, set `ALPHALOC_DEFAULT_AP_PASS` at build time (see below).

Earlier versions used the public password `alphaloc1234`. Devices still using it
switch to a generated one, unless the build sets `ALPHALOC_DEFAULT_AP_PASS`.

**Paired cameras**: AlphaLoc can store a few pairings, and the page shows how many
are in use. When all are used, a new camera cannot pair. **Forget all** removes
every pairing, including phones paired for BLE configuration. Then pair each
camera again (see above), after deleting AlphaLoc on the camera.

To enable this, set the build flag (`ALPHALOC_WIFI_WEB=1` in `platformio.ini`).

#### Method B: BLE Configuration

You can use a generic BLE app (like nRF Connect) to write to the configuration service.

**Service UUID**: `A17E0001-1F4A-4F5B-9E5A-7B79D5B4F0B1`

The service answers only during the config window and only to the app connected
to it. When the window closes, the connection ends. Passwords can be written but
not read.

| Characteristic Name | UUID (`A17Exxxx-1F4A-4F5B-9E5A-7B79D5B4F0B1`) | R/W | Type (Over BLE) | Description |
| ------------------- | --------------------- | --- | --------------- | ----------- |
| Camera Name Prefix  | `A17E0002`         | R/W | String          | Camera name identifier |
| Camera MAC Prefix   | `A17E0003`         | R/W | String          | MAC address filter |
| Timezone Offset     | `A17E0004`         | R/W | String (Int)    | Minutes from UTC. Writing switches to manual offsets |
| DST Offset          | `A17E0005`         | R/W | String (Int)    | Daylight Savings offset (minutes). Writing switches to manual offsets |
| Wifi SSID           | `A17E0007`         | R/W | String          | Station SSID |
| Wifi Password       | `A17E0008`         | W   | String          | Station Password |
| AP SSID             | `A17E0009`         | R/W | String          | Access Point SSID |
| AP Password         | `A17E000A`         | W   | String          | Access Point Password |
| Max GPS Age         | `A17E000B`         | R/W | String (Int)    | Max age of GPS lock in seconds |
| GPS Lock            | `A17E000C`         | R   | String (0/1)    | 1 when GPS lock is valid |
| GPS Satellites      | `A17E000D`         | R   | String (Int)    | Satellites in use (from GGA) |
| GPS Constellations  | `A17E000E`         | R   | String (Int)    | Systems used for the position. Bitmask: 1=GPS, 2=GLONASS, 4=Galileo, 8=BeiDou |
| Camera Connected    | `A17E000F`         | R   | String (0/1)    | BLE camera link active |
| Camera Bonded       | `A17E0010`         | R   | String (0/1)    | Link bonded (after pairing) |

#### Build-Time Secrets (Recommended)

If you want to keep WiFi credentials and camera filters out of git, place them in `platformio.secrets.ini` and keep the file ignored. The build merges these flags into every environment via `platformio.ini`.

Example `platformio.secrets.ini` with all supported defaults:

```ini
[secrets]
build_flags =
  -DALPHALOC_DEFAULT_WIFI_SSID="\"MyWifi\""
  -DALPHALOC_DEFAULT_WIFI_PASS="\"MyPass\""
  -DALPHALOC_DEFAULT_AP_SSID="\"AlphaLoc\""
  -DALPHALOC_DEFAULT_AP_PASS="\"AlphaLocPass\""
  -DALPHALOC_DEFAULT_CAMERA_NAME_PREFIX="\"SonyA7\""
  -DALPHALOC_DEFAULT_CAMERA_MAC_PREFIX="\"AA:BB:CC\""
```

These values are used as defaults on first boot (or after a factory reset) and can still be changed later via the WiFi or BLE config UIs.

### 7. Track Log

AlphaLoc can record where you were and export it as a GPX file for map and photo
software. Switch on **Record Positions** on the web page. It is off by default,
because a lost or stolen device would show where you have been.

- **What is recorded**: position, time and number of satellites, while there is a
  fix. A new point is stored after moving about 15 meters, but at most every 10
  seconds, or after 5 minutes without moving.
- **Deletion**: positions are deleted after 7 days (1 to 90 can be set), also
  after you switch the log off. AlphaLoc deletes them from the flash memory once an
  hour. It needs the time from GPS for this, so nothing is deleted while it is
  switched off or before it had a fix.
- **Clock checks**: recording and automatic deletion pause if GPS time is more
  than a day before the firmware build time or more than five years after the
  newest saved point. The one-day allowance covers time zones. If the device
  really has been unused that long, download the track and use **Delete track**
  to resume recording. These checks protect the log only. A receiver reporting
  a wrong date can still send that date to the camera.
- **Space**: about 65,000 points, enough for a week of moving without a break.
  When it is full, the oldest are overwritten.
- **Download and deletion**: once something is recorded, the web page has a link
  to download all of it, and a button to delete all of it.
- **Password**: while the log is on or holds positions, the web page asks for the
  hotspot password when you open it over your own WiFi. Enter any user name. The
  log cannot be used without a hotspot password.

The positions are not encrypted, neither in the flash memory nor, on your own
WiFi, during the download (HTTP). Someone with the device can read the flash
memory over USB.

The log has its own flash partition. Updating from an earlier version keeps the
settings, but has to be done over USB with PlatformIO, which also writes the new
partition table.

## BLE Client Details (Camera Link)

AlphaLoc acts as a BLE client to Sony cameras

### Advertisement Filters

- **Manufacturer data**: company ID `0x012D`, product ID `0x0003`
- **Optional name prefix filter**: `camera_name_prefix` (if set)
- **Optional MAC prefix filter**: `camera_mac_prefix` (if set)
- **Pairing menu** (new or replacement pairings): tag `0x22` in the manufacturer data,
  bit `0x40`, is set while the menu is open

Paired cameras connect as soon as they are seen, whatever their name. The MAC
filter applies to all cameras. Unpaired cameras are ignored, except during the
configuration window or if nothing is paired yet. If a camera is already paired,
AlphaLoc looks for it for 10 seconds before trying an unpaired one. A camera that
does not complete pairing is ignored for 15 seconds.

An interrupted save can leave only one of the two Bluetooth pairing records.
AlphaLoc requires both records and the camera's encryption key to reconnect as
a paired device. To repair an incomplete pairing, open the configuration window
and the camera's pairing menu. **Forget all** also clears incomplete pairings.

AlphaLoc waits until the pairing menu of an unpaired camera is open. Before that,
the camera would not answer and block the connection until pairing times out. A
camera that does not send the tag is tried anyway.

If a paired camera rejects its key, open the camera's pairing menu during
AlphaLoc's configuration window to pair again. If the window is closed or the
camera reports that its menu is closed, AlphaLoc keeps the pairing, disconnects
and tries again after 15 seconds. Cameras that omit the menu tag can still pair
again during the window.
If the link drops during encryption, AlphaLoc can retry that camera immediately
once. Further drops incur the same 15-second wait until encryption succeeds.

By default, AlphaLoc listens for camera advertisements for 45 ms out of every
50 ms (90%). The scan duty cycle stays the same on USB and battery power, even
after hours of searching. Scanning stops as soon as a camera is selected.

### Services and Identifiers

AlphaLoc looks for two Sony services (UUIDs are built from 16-bit IDs using the Sony base UUID):

```
Sony base UUID (constructed):
  00000000-0000-8000-ffff-ffff-ffff-ffff
  with 16-bit words inserted at positions:
    first = 0xDD00 / 0xFF00
    second = 0xDD00 / 0xFF00
```

It accepts either 128-bit UUIDs or 16-bit UUIDs:

- **Location Service**: `0xDD00`
- **Remote Service**: `0xFF00`

### Characteristic Discovery

Within those services, AlphaLoc searches for:

**Location Service (DD00)**

- `0xDD21`: Flags read to determine if TZ/DST are required. If it is
  missing, AlphaLoc sends them
- `0xDD01`: Status notifications; reports location linking switched on or off
- `0xDD30`: Lock location (0x00 - Off, 0x01 - On)
- `0xDD31`: Enable location updates (0x00 - Off, 0x01 - On)

  `0xDD30` and `0xDD31` do not exist in older camera firmware. If both are
  missing, AlphaLoc sends locations without them.
- `0xDD11`: Location write characteristic; used for sending GPS payloads

Data is a 95 byte buffer. If the `0xDD21` flag does not ask for TZ/DST, it is 91 bytes
without the fields marked `*`, and the length is `0x59`.

| Offset    | Description                                                  | Remark                                           |
|-----------|--------------------------------------------------------------|--------------------------------------------------|
| [0:1]     | Payload Length (exclude these two bytes)                     | 0x5D = 93 bytes                                  |
| [2:4]     | Fixed Data                                                   | 0x0802FC                                         |
| [5]       | Flag of transmitting timezone offset and DST offset required | 0x03 for transmit and 0x00 for do not transmit   |
| [6:10]    | Fixed Data                                                   | 0x0000101010                                     |
| [11:14]   | Latitude (multiplied by 10000000)                            | 0x0BF79E5E = 200777310 / 10000000 = 20.077731    |
| [15:18]   | Longitude (multiplied by 10000000) 	                       | 0x41C385A7 = 1103332775 / 10000000 = 110.3332775 |
| [19:20]   | 	UTC Year                                                   | 0x07E4 = 2020                                    |
| [21]      | 	UTC Month                                                  | 0x0B = 11                                        |
| [22]      | 	UTC Day                                                    | 0x05 = 5                                         |
| [23]      | 	UTC Hour                                                   | 0x04 = 4                                         |
| [24]      | 	UTC Minute                                                 | 0x02 = 2                                         |
| [25]      | 	UTC Second                                                 | 0x2A = 42                                        |
| [26:90]   | 	Zeros  	                                                   | 0x00                                             |
| *[91:92]  | 	Difference between UTC and current timezone in minutes     | 0x01E0 = 480min = 8h (UTC+8)                     |
| *[93:94]  | 	Difference for DST in current timezone in minutes          |                                                  |

**Remote Service (FF00)**

- `0xFF02` (notification characteristic; CCCD `0x2902`)

### Connection/Discovery Flow (simplified)

AlphaLoc requests a 15 ms Bluetooth connection interval during setup. Once the
camera enables or explicitly refuses location updates, AlphaLoc requests the
normal 30–50 ms range to save battery, unless the camera chose its own interval.
If the link drops during setup, AlphaLoc remembers to use the normal range for
that camera in RAM.

The Sony A7V negotiated an MTU of 256 bytes in testing. If a camera leaves
the MTU request unanswered for five seconds, AlphaLoc reconnects on the next
setup check and skips that request for the camera. It can send locations in
multiple parts at the default MTU of 23 bytes.

```
ADV (Sony) --> connect --> encrypt --> request larger MTU
  |
  +--> discover DD00 (Location Service)
  |      +--> find DD11, DD21, DD30, DD31
  |      +--> read DD21 flag byte
  |      +--> enable location writes (DD30, DD31)
  |      +--> write the first location to DD11
  |
  +--> after the first accepted location:
         +--> enable DD01 notifications
         +--> discover FF00 (Remote Service), find FF02 and its CCCD (0x2902)
         +--> enable FF02 notifications
```

### Sending Location

A location is sent once the camera is ready, when the GPS module gets or regains
a fix, when the camera focuses, and at the **Send Interval**:
- Builds a Sony-compatible location payload
- Writes to `DD11` and checks the camera's answer. After three rejected writes in
  a row, or an explicit refusal, location is enabled again (`DD30`, `DD31`). If
  the camera refuses, AlphaLoc stays connected and asks again every 10 seconds.
- Subscribes to `DD01` after the first accepted write, to learn when location
  linking is switched on or off on the camera
- Then looks for `FF02` and enables its notifications, to send a fresh location when the camera focuses

## Configuration Options

- **Advanced → Bluetooth scan duty cycle** controls how much time AlphaLoc spends listening while searching. Choose 30%, 60%, 80%, 90% (default) or 100% for continuous scanning. Higher values favor faster discovery and use more power. Saving applies the setting on the next scan round without a restart.
- **Camera Name Prefix**: Limits connection to new cameras whose name starts with this text (Default: empty, any camera). Already paired cameras always connect.
- **Time Zone**: Used with GPS time to send the camera the current UTC and daylight saving offsets. Fixed offsets in minutes can be set instead.
- **Max GPS Age** controls how long to keep sending the last known location if GPS signal is lost. The range is 15 to 3600 seconds, with a default of 300. AlphaLoc raises older settings below 15 seconds to 15 when it loads them. Reused locations are sent with their fix date/time advanced by the time elapsed since the fix. While the last position is held, the GPS LED is yellow and the display shows `GPS HOLD`.

## Building

This project uses the Espressif IoT Development Framework (ESP-IDF) within PlatformIO.
Check `platformio.ini` for build flags and pin definitions.

```ini
; Example Override
build_flags =
  -DGPS_UART_TX_PIN=5
  -DGPS_UART_RX_PIN=4
```

### Build Environments

The `platformio.ini` file defines several build environments for different purposes:

*   **`env:esp32c6`**: The standard production build for the ESP32-C6. Optimized for size. AlphaLoc itself logs nothing, and the system only warnings and errors.
*   **`env:esp32c6-debug`**: A debugging environment.
    *   Enables verbose logging (`ALPHALOC_VERBOSE=1`).
    *   **Enables Fake GPS (`ALPHALOC_FAKE_GPS=1`)**: Simulates a stationary location (Munich) for testing without a GPS module or satellite lock. The camera may set its clock to the wrong time, see `ALPHALOC_FAKE_GPS`. Track recording and automatic deletion are disabled.
*   **`env:esp32c6-debug-gps`**: Debugging environment using *real* GPS data but with verbose logging enabled.
*   **`env:esp32s3`**: The same for the ESP32-S3.
*   **`env:esp32s3-debug`**: A debugging environment.
    *   Enables verbose logging (`ALPHALOC_VERBOSE=1`).
    *   **Enables Fake GPS (`ALPHALOC_FAKE_GPS=1`)**: Simulates a stationary location (Munich) for testing without a GPS module or satellite lock. The camera may set its clock to the wrong time, see `ALPHALOC_FAKE_GPS`. Track recording and automatic deletion are disabled.
*   **`env:esp32s3-debug-gps`**: Debugging environment using *real* GPS data but with verbose logging enabled.
*   **`env:esp32s3-compact`**, **`env:esp32s3-oledwing`** and **`env:esp32s3-rgb`**: `esp32s3` with the 0.49" display, the OLED FeatherWing or the 1.5" RGB display. For another environment, add the matching `${common.display_..._build_flags}` to its `build_flags`.

### Build Flags

You can customize the firmware behavior using these compilation flags in `platformio.ini`:

| Flag | Description | Default |
|------|-------------|---------|
| `ALPHALOC_WIFI_WEB` | Enable internal settings web server. Set to `0` to remove WiFi stack and save power/flash. | `1` |
| `ALPHALOC_BLE_CONFIG` | **Enable BLE configuration service.** Note: During the config window, anyone nearby can then read and change the settings via BLE, except for reading passwords! | `0` (DISABLED) |
| `ALPHALOC_VERBOSE` | Enable extensive debug logging to serial UART. | `0` |
| `ALPHALOC_FAKE_GPS` | Ignore UART GPS and output a static test location. The time is the build time plus the time since power-on, so it is wrong. Switch off the automatic time correction of the camera, or check its clock afterwards. Track recording and automatic deletion are disabled. Download and **Delete track** still work. | `0` |
| `ALPHALOC_NEOPIXEL_PIN`| GPIO pin number for the WS2812B NeoPixel. | (Board dependent) |
| `ALPHALOC_BUTTON_PIN`, `ALPHALOC_BUTTON_2_PIN` | GPIO pins of buttons that connect to ground. Both do the same. | BOOT button; button A in `esp32s3-oledwing` |
| `ALPHALOC_BATTERY_MONITOR` | Enable MAX17048 / LC709203F battery monitor over I2C. | `0` |
| `ALPHALOC_BATTERY_OFF_MV` | Switch off below this battery voltage, in millivolts, see below. `0` never switches off. | `3400` |
| `ALPHALOC_BATTERY_SDA_PIN` | I2C SDA pin for battery monitor. | (Board dependent) |
| `ALPHALOC_BATTERY_SCL_PIN` | I2C SCL pin for battery monitor. | (Board dependent) |
| `ALPHALOC_BATTERY_I2C_POWER_PIN` | Optional power-enable pin for I2C battery monitor. | (Unset) |
| `ALPHALOC_DISPLAY_SSD1315` | Enable the 64x32 display. Uses the I2C pins of the battery monitor, and keeps `ALPHALOC_BATTERY_I2C_POWER_PIN` on. | `0` |
| `ALPHALOC_DISPLAY_SSD1306` | Enable the 128x32 display. Uses the I2C bus in the same way. | `0` |
| `ALPHALOC_DISPLAY_I2C_ADDR` | I2C address of the 64x32 or 128x32 display. | `0x3C` |
| `ALPHALOC_DISPLAY_COLUMN_OFFSET` | First column of the 64x32 or 128x32 display. On the 64x32 display, try `0` if the picture is cut off or shifted. | `32` (64x32), `0` (128x32) |
| `ALPHALOC_DISPLAY_SSD1351` | Enable the 128x128 RGB display. | `0` |
| `ALPHALOC_DISPLAY_MOSI_PIN`, `_SCK_PIN`, `_CS_PIN`, `_DC_PIN`, `_RST_PIN` | Pins of the RGB display. | (Board dependent) |
| `ALPHALOC_DISPLAY_ROTATION` | Quarter turns: `0` to `3`, or `0` and `2` on the one-colour displays. | `0` (`3` in `esp32s3-rgb`) |
| `ALPHALOC_LC709203F_APA` | LC709203F pack-size adjustment for a standard 3.7 V / 4.2 V LiPo. | `0x10` (500 mAh) |
| `GPS_UART_TX_PIN` | TX Pin for GPS Serial (Connects to GPS RX). | (Board dependent) |
| `GPS_UART_RX_PIN` | RX Pin for GPS Serial (Connects to GPS TX). | (Board dependent) |
| `GPS_UART_BAUD` | Baud rate of the GPS module. | `9600` |
| `ALPHALOC_STEMMA_QT_DISABLE_PIN` | Pin that switches off the power of an unused STEMMA QT connector. Do not set it on the Feather ESP32-S3 (pin 7), where the battery monitor needs that power. | (Unset) |
| `ALPHALOC_LIGHT_SLEEP` | Experimental, do not enable: GPS data is lost while the chip sleeps. | `0` |
| `ALPHALOC_FACTORY_RESET` | If set to `1`, allows erasing NVS when initialization requires it, losing saved settings and bonds. Without it, AlphaLoc then runs with the default settings and without the config window. While NVS is unavailable, pairings cannot persist across power cycles and AlphaLoc may allow first pairing on each boot. | Undefined |

Battery monitoring is optional: USB-powered operation continues without a
battery. Unavailable readings show **Battery: n/a** in the web UI and skip the
battery LED flash. A missing or failing gauge is retried every minute.

For older Feather ESP32-S3 boards with an LC709203F, set
`ALPHALOC_LC709203F_APA` to suit your pack. Manufacturer examples for the
standard LiPo profile are `0x08` (100 mAh), `0x0B` (200 mAh), `0x10` (500 mAh),
`0x19` (1000 mAh), `0x2D` (2000 mAh), and `0x36` (3000 mAh). The firmware uses
I2C temperature mode with a fixed 25°C assumption, so percentage accuracy
depends on pack calibration and temperature. See the
[LC709203F datasheet](https://cdn-learn.adafruit.com/assets/assets/000/094/597/original/LC709203F-D.PDF).
The [Feather schematic](https://github.com/adafruit/Adafruit-Feather-ESP32-S3-PCB/blob/main/Adafruit%20ESP32-S3%208MB%20No%20PSRAM.sch)
has no dedicated battery-presence signal. Without a battery, the gauge measures
the charger instead. Above 4.21 V, the voltage comes from the charger, and
AlphaLoc shows **on USB power** instead of a level. A full battery on USB can
show this too. Without a battery, a wrong level can show for the first 10 seconds
after power-on.

#### Low Battery

With a battery monitor (ESP32-S3), AlphaLoc switches itself off when three
readings in a row, 10 seconds apart, are below 3.4 V. This protects the battery
from being discharged too far. The LED and display go dark and the camera loses
the connection. Charge the battery, then press **BOOT** or **RESET** to start again.

- With an almost empty battery, AlphaLoc can also switch off while charging. Wait a
  few minutes before starting it.
- Only MediaTek receivers such as the Adafruit Ultimate GPS go into standby. Others,
  such as the u-blox NEO-6M, keep running and can still empty the battery in a day
  or less. Use a power switch with them.
- The ESP32-C6 build cannot measure the battery and does not switch off.

**Security Best Practices:**
- Keep `ALPHALOC_BLE_CONFIG=0` in production builds
- Only enable BLE config for initial setup in controlled environments
- Use WiFi config (`ALPHALOC_WIFI_WEB=1`) with strong AP password instead
- Set your own hotspot password on the web page after first boot
- Before passing AlphaLoc on, export any tracks you want to keep. Run
  `pio run -e <environment> -t erase` for your board to erase the entire flash.
  This removes the firmware, settings, pairing keys and track log. It also
  clears old passwords the WiFi driver may have saved in earlier releases.
  A firmware update alone leaves those copies in place. Rebuild and flash
  without personal credentials in `platformio.secrets.ini`.
- Treat a lost or stolen AlphaLoc like a lost key. The WiFi passwords and the
  pairing keys of your cameras are stored unencrypted, and anyone with USB access
  can read them. Change the password of your WiFi network, and delete AlphaLoc in
  the Bluetooth settings of each camera. A guest or phone hotspot instead of your
  home network limits the damage. The same goes for the positions of the track
  log, if you use it. ESP32 flash encryption would prevent this, but
  it cannot be undone and is not set up here.

### Tests

[test/host](test/host/) has tests that run on the development machine.
`test/host/run.sh` runs all of them. Each file starts with the command that
builds and runs it alone.

## References

There is a bunch of work done by others before me which greatly helped figuring out how the BLE protocol works with the Sony Alpha cameras. I'm sure I'm forgetting a bunch but to at least name a few:

- https://github.com/dzwiedziu-nkg/esp32-a7iv-rc
- https://github.com/ekutner/camera-gps-link
- https://github.com/whc2001/ILCE7M3ExternalGps
- And many more (search GitHub for one of the unique identifiers such as the service UUIDs).
