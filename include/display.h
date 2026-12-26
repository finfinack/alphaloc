#ifndef ALPHALOC_DISPLAY_H
#define ALPHALOC_DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

// Set one of these to 1 via build_flags to enable a display.
#ifndef ALPHALOC_DISPLAY_SSD1315
#define ALPHALOC_DISPLAY_SSD1315 0 // 64x32, one colour, I2C
#endif
#ifndef ALPHALOC_DISPLAY_SSD1306
#define ALPHALOC_DISPLAY_SSD1306 0 // 128x32, one colour, I2C
#endif
#ifndef ALPHALOC_DISPLAY_SSD1351
#define ALPHALOC_DISPLAY_SSD1351 0 // 128x128, RGB, SPI
#endif
#if ALPHALOC_DISPLAY_SSD1315 + ALPHALOC_DISPLAY_SSD1306 +                      \
        ALPHALOC_DISPLAY_SSD1351 >                                             \
    1
#error "Enable only one display"
#endif
#define ALPHALOC_DISPLAY_I2C                                                   \
  (ALPHALOC_DISPLAY_SSD1315 || ALPHALOC_DISPLAY_SSD1306)
#define ALPHALOC_DISPLAY (ALPHALOC_DISPLAY_I2C || ALPHALOC_DISPLAY_SSD1351)

#if ALPHALOC_DISPLAY_SSD1351
#define DISPLAY_WIDTH 128
#define DISPLAY_HEIGHT 128
#define DISPLAY_BITS_PER_PIXEL 4
#elif ALPHALOC_DISPLAY_SSD1306
#define DISPLAY_WIDTH 128
#define DISPLAY_HEIGHT 32
#define DISPLAY_BITS_PER_PIXEL 1
#else
#define DISPLAY_WIDTH 64
#define DISPLAY_HEIGHT 32
#define DISPLAY_BITS_PER_PIXEL 1
#endif
#define DISPLAY_FRAME_SIZE                                                     \
  (DISPLAY_WIDTH * DISPLAY_HEIGHT * DISPLAY_BITS_PER_PIXEL / 8)

typedef enum {
  DISPLAY_CAMERA_OFF = 0, // Not connected.
  DISPLAY_CAMERA_PAIR,    // Connected but not bonded.
  DISPLAY_CAMERA_WAIT,    // Bonded but not accepting locations.
  DISPLAY_CAMERA_IDLE,    // Accepting locations, but none was sent recently.
  DISPLAY_CAMERA_OK,
} display_camera_t;

typedef enum {
  DISPLAY_GPS_NONE = 0,
  DISPLAY_GPS_HOLD, // No lock, but the last position is still sent.
  DISPLAY_GPS_WEAK,
  DISPLAY_GPS_OK,
  DISPLAY_GPS_FAKE,
} display_gps_t;

typedef struct {
  display_camera_t camera;
  bool two_cameras; // They take turns, see alternate.
  display_camera_t camera_2;
  display_gps_t gps;
  uint8_t satellites; // In use.
  // While searching, see gps.h.
  uint8_t visible;
  uint8_t strong;
  bool position_known;
  bool position_expired; // Too old to be sent to the camera.
  uint32_t position_age_s;
  bool battery_known;
  uint8_t battery_percent;
  bool usb_power; // Without battery_known, see battery.h.
  bool wifi_on;
  // The 64x32 display has no room for these. Empty if there is none.
  char wifi_address[16];
  char hotspot_pass[16]; // Only if generated and needed for the web page.
  bool alternate; // Changes every few seconds, for lines that take turns.
} display_status_t;

// Returns false if the display does not respond. Call from the task that uses
// the display.
bool display_init(void);
void display_show_boot(bool dot_on);
// Call about once a second. After a status change, the display is bright for a
// minute, then dim. It is off after off_after_s seconds, but not while WiFi is on
// or if off_after_s is 0. The picture moves slightly to limit burn-in. After a
// fault, the display is set up again.
void display_show_status(const display_status_t *status, uint32_t off_after_s);
// Makes the next update bright and on, as after a status change. Call from the
// same task.
void display_wake(void);

// Draws the status lines, moved by dx and dy pixels, into a frame. The
// one-colour frames have 1 bit per pixel in SSD1306 page order. The RGB frame has
// 4 bits per pixel, left pixel in the high nibble, for display_status_palette.
void display_render_status(const display_status_t *status, int dx, int dy,
                           uint8_t frame[DISPLAY_FRAME_SIZE]);
extern const uint16_t display_status_palette[16]; // RGB565

// Implemented once per panel, in display_ssd*.c.
// Leaves the panel off. Can be called again to set it up anew.
bool display_panel_init(void);
// The palette is RGB565 and ignored by the one-colour panels.
bool display_panel_draw(const uint8_t frame[DISPLAY_FRAME_SIZE],
                        const uint16_t palette[16]);
bool display_panel_set_on(bool on);
bool display_panel_set_dim(bool dim);

#endif
