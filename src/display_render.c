// Draws the status screen. No ESP-IDF calls, so that it can be tested on the
// development machine, see test/host/test_display.c.

#include "display.h"

#if ALPHALOC_DISPLAY

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define GLYPH_WIDTH 5
#define GLYPH_HEIGHT 7
#define GLYPH_ADVANCE 6

typedef enum {
  COLOR_BLACK = 0,
  COLOR_INK,
  COLOR_GOOD,
  COLOR_WEAK,
  COLOR_OFF,
  COLOR_PAIRING,
  COLOR_UNKNOWN,
  COLOR_IDLE,
} color_t;

#define RGB565(r, g, b)                                                        \
  (uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3))

const uint16_t display_status_palette[16] = {
    [COLOR_BLACK] = 0,
    [COLOR_INK] = RGB565(0xF5, 0xF4, 0xF0),
    [COLOR_GOOD] = RGB565(0x3D, 0xDC, 0x5B),
    [COLOR_WEAK] = RGB565(0xFF, 0xB4, 0x00),
    [COLOR_OFF] = RGB565(0xFF, 0x5A, 0x52),
    [COLOR_PAIRING] = RGB565(0x5B, 0x93, 0xFF),
    [COLOR_UNKNOWN] = RGB565(0x9A, 0xA3, 0xAF),
    [COLOR_IDLE] = RGB565(0x3D, 0xD6, 0xE0),
};

typedef struct {
  char c;
  uint8_t rows[GLYPH_HEIGHT]; // Leftmost pixel in bit 4.
} glyph_t;

// Only the characters the screens use.
static const glyph_t GLYPHS[] = {
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
    // For generated hotspot passwords, which have no l and o.
    {'a', {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}},
    {'b', {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x1E}},
    {'c', {0x00, 0x00, 0x0F, 0x10, 0x10, 0x10, 0x0F}},
    {'d', {0x01, 0x01, 0x0F, 0x11, 0x11, 0x11, 0x0F}},
    {'e', {0x00, 0x00, 0x0E, 0x11, 0x1F, 0x10, 0x0E}},
    {'f', {0x06, 0x08, 0x1E, 0x08, 0x08, 0x08, 0x08}},
    {'g', {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x0E}},
    {'h', {0x10, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x11}},
    {'i', {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}},
    {'j', {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}},
    {'k', {0x10, 0x10, 0x12, 0x14, 0x18, 0x14, 0x12}},
    {'m', {0x00, 0x00, 0x1A, 0x15, 0x15, 0x15, 0x15}},
    {'n', {0x00, 0x00, 0x1E, 0x11, 0x11, 0x11, 0x11}},
    {'p', {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10}},
    {'q', {0x00, 0x00, 0x0F, 0x11, 0x0F, 0x01, 0x01}},
    {'r', {0x00, 0x00, 0x16, 0x19, 0x10, 0x10, 0x10}},
    {'s', {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E}},
    {'t', {0x08, 0x08, 0x1E, 0x08, 0x08, 0x09, 0x06}},
    {'u', {0x00, 0x00, 0x11, 0x11, 0x11, 0x11, 0x0F}},
    {'v', {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'w', {0x00, 0x00, 0x11, 0x15, 0x15, 0x15, 0x0A}},
    {'x', {0x00, 0x00, 0x11, 0x0A, 0x04, 0x0A, 0x11}},
    {'y', {0x00, 0x00, 0x11, 0x11, 0x0F, 0x01, 0x0E}},
    {'z', {0x00, 0x00, 0x1F, 0x02, 0x04, 0x08, 0x1F}},
};

static void set_pixel(uint8_t *frame, int x, int y, color_t color) {
  if (x < 0 || x >= DISPLAY_WIDTH || y < 0 || y >= DISPLAY_HEIGHT) {
    return;
  }
#if DISPLAY_BITS_PER_PIXEL == 1
  if (color != COLOR_BLACK) {
    frame[(y / 8) * DISPLAY_WIDTH + x] |= (uint8_t)(1U << (y % 8));
  }
#else
  uint8_t *byte = &frame[(y * DISPLAY_WIDTH + x) / 2];
  if (x % 2 == 0) {
    *byte = (uint8_t)((*byte & 0x0F) | (color << 4));
  } else {
    *byte = (uint8_t)((*byte & 0xF0) | color);
  }
#endif
}

static void draw_text(uint8_t *frame, int x, int y, int scale,
                      const char *text) {
  for (; *text != '\0'; ++text, x += GLYPH_ADVANCE * scale) {
    for (size_t i = 0; i < sizeof(GLYPHS) / sizeof(GLYPHS[0]); ++i) {
      if (GLYPHS[i].c != *text) {
        continue;
      }
      for (int py = 0; py < GLYPH_HEIGHT * scale; ++py) {
        for (int px = 0; px < GLYPH_WIDTH * scale; ++px) {
          if (GLYPHS[i].rows[py / scale] & (0x10 >> (px / scale))) {
            set_pixel(frame, x + px, y + py, COLOR_INK);
          }
        }
      }
      break;
    }
  }
}

#define LINE_SIZE 24

static display_camera_t shown_camera(const display_status_t *status) {
  return status->two_cameras && status->alternate ? status->camera_2
                                                  : status->camera;
}

static void format_camera(const display_status_t *status, char *line) {
  static const char *const words[] = {
      [DISPLAY_CAMERA_OFF] = "OFF",
      [DISPLAY_CAMERA_PAIR] = "PAIR",
      [DISPLAY_CAMERA_WAIT] = "WAIT",
      [DISPLAY_CAMERA_IDLE] = "IDLE",
      [DISPLAY_CAMERA_OK] = "OK",
  };
  // "CAM1 PAIR" would not fit on the RGB display.
  const char *label = !status->two_cameras ? "CAM"
                      : status->alternate  ? "C2"
                                           : "C1";
  snprintf(line, LINE_SIZE, "%s %s", label, words[shown_camera(status)]);
}

static void format_gps(const display_status_t *status, char *line) {
  static const char *const words[] = {
      [DISPLAY_GPS_NONE] = "NONE",
      [DISPLAY_GPS_HOLD] = "HOLD",
      [DISPLAY_GPS_WEAK] = "WEAK",
      [DISPLAY_GPS_OK] = "OK",
      [DISPLAY_GPS_FAKE] = "FAKE",
  };
  snprintf(line, LINE_SIZE, "GPS %s", words[status->gps]);
}

static void format_satellites(const display_status_t *status, char *line) {
  if (status->gps > DISPLAY_GPS_HOLD) {
    snprintf(line, LINE_SIZE, "SAT %u", (unsigned)status->satellites);
    return;
  }
  // Searching. One digit for the strong ones, or it would not fit on the RGB
  // display. A fix needs 4.
  snprintf(line, LINE_SIZE, "SAT %u/%u",
           (unsigned)(status->strong > 9 ? 9 : status->strong),
           (unsigned)(status->visible > 99 ? 99 : status->visible));
}

static void format_age(const display_status_t *status, char *line) {
  uint32_t age = status->position_age_s;
  if (!status->position_known) {
    snprintf(line, LINE_SIZE, "AGE --");
  } else if (age <= 999) {
    snprintf(line, LINE_SIZE, "AGE %" PRIu32 "S", age);
  } else {
    uint32_t minutes = age / 60;
    snprintf(line, LINE_SIZE, "AGE %" PRIu32 "M",
             minutes > 999 ? 999 : minutes);
  }
}

static void format_battery(const display_status_t *status, char *line) {
  if (status->battery_known) {
    snprintf(line, LINE_SIZE, "BAT %u%%", (unsigned)status->battery_percent);
  } else if (status->usb_power) {
    snprintf(line, LINE_SIZE, "BAT USB");
  } else {
    snprintf(line, LINE_SIZE, "BAT --");
  }
}

static void format_wifi(const display_status_t *status, char *line) {
  snprintf(line, LINE_SIZE, "WIFI %s", status->wifi_on ? "ON" : "OFF");
}

#if ALPHALOC_DISPLAY_SSD1315

void display_render_status(const display_status_t *status, int dx, int dy,
                           uint8_t frame[DISPLAY_FRAME_SIZE]) {
  char line[LINE_SIZE];
  memset(frame, 0, DISPLAY_FRAME_SIZE);

  format_camera(status, line);
  draw_text(frame, dx, dy, 1, line);
  format_gps(status, line);
  draw_text(frame, dx, 8 + dy, 1, line);

  // Four lines fit. Show the age only while an old position is in use, and the
  // battery once WiFi is off.
  if (status->gps <= DISPLAY_GPS_HOLD && status->position_known) {
    format_age(status, line);
  } else {
    format_satellites(status, line);
  }
  draw_text(frame, dx, 16 + dy, 1, line);
  if (status->wifi_on) {
    format_wifi(status, line);
  } else {
    format_battery(status, line);
  }
  draw_text(frame, dx, 24 + dy, 1, line);
}

#elif ALPHALOC_DISPLAY_SSD1306

#define ROW_HEIGHT 11
#define RIGHT_COLUMN 66

void display_render_status(const display_status_t *status, int dx, int dy,
                           uint8_t frame[DISPLAY_FRAME_SIZE]) {
  char line[LINE_SIZE];
  memset(frame, 0, DISPLAY_FRAME_SIZE);

  format_camera(status, line);
  draw_text(frame, dx, dy, 1, line);
  format_gps(status, line);
  draw_text(frame, RIGHT_COLUMN + dx, dy, 1, line);
  format_satellites(status, line);
  draw_text(frame, dx, ROW_HEIGHT + dy, 1, line);
  format_age(status, line);
  draw_text(frame, RIGHT_COLUMN + dx, ROW_HEIGHT + dy, 1, line);

  // How to reach the web page replaces the last row while WiFi is on.
  if (status->hotspot_pass[0] != '\0' && status->alternate) {
    snprintf(line, sizeof(line), "PASS %s", status->hotspot_pass);
    draw_text(frame, dx, 2 * ROW_HEIGHT + dy, 1, line);
  } else if (status->wifi_address[0] != '\0') {
    snprintf(line, sizeof(line), "WIFI %s", status->wifi_address);
    draw_text(frame, dx, 2 * ROW_HEIGHT + dy, 1, line);
  } else {
    format_battery(status, line);
    draw_text(frame, dx, 2 * ROW_HEIGHT + dy, 1, line);
    format_wifi(status, line);
    draw_text(frame, RIGHT_COLUMN + dx, 2 * ROW_HEIGHT + dy, 1, line);
  }
}

#else

#define ROW_HEIGHT 17
#define ROW_TOP 3
#define TEXT_SCALE 2
#define DOT_SIZE 10
#define DOT_LEFT 4
#define TEXT_LEFT 22
#define ADDRESS_TOP 106
#define PASS_TOP 116

static void draw_dot(uint8_t *frame, int left, int top, color_t color) {
  // Compare in half pixels from the centre, to keep the circle symmetric.
  for (int y = 0; y < DOT_SIZE; ++y) {
    for (int x = 0; x < DOT_SIZE; ++x) {
      int cx = 2 * x + 1 - DOT_SIZE;
      int cy = 2 * y + 1 - DOT_SIZE;
      if (cx * cx + cy * cy <= DOT_SIZE * DOT_SIZE) {
        set_pixel(frame, left + x, top + y, color);
      }
    }
  }
}

static void draw_row(uint8_t *frame, int row, int dx, int dy, color_t dot,
                     const char *line) {
  int top = ROW_TOP + row * ROW_HEIGHT + dy;
  if (dot != COLOR_BLACK) {
    int dot_top = top + (GLYPH_HEIGHT * TEXT_SCALE - DOT_SIZE) / 2;
    draw_dot(frame, DOT_LEFT + dx, dot_top, dot);
  }
  draw_text(frame, TEXT_LEFT + dx, top, TEXT_SCALE, line);
}

void display_render_status(const display_status_t *status, int dx, int dy,
                           uint8_t frame[DISPLAY_FRAME_SIZE]) {
  static const color_t camera_colors[] = {
      [DISPLAY_CAMERA_OFF] = COLOR_OFF,
      [DISPLAY_CAMERA_PAIR] = COLOR_PAIRING,
      [DISPLAY_CAMERA_WAIT] = COLOR_WEAK,
      [DISPLAY_CAMERA_IDLE] = COLOR_IDLE,
      [DISPLAY_CAMERA_OK] = COLOR_GOOD,
  };
  static const color_t gps_colors[] = {
      [DISPLAY_GPS_NONE] = COLOR_OFF,
      [DISPLAY_GPS_HOLD] = COLOR_WEAK,
      [DISPLAY_GPS_WEAK] = COLOR_WEAK,
      [DISPLAY_GPS_OK] = COLOR_GOOD,
      [DISPLAY_GPS_FAKE] = COLOR_UNKNOWN,
  };
  char line[LINE_SIZE];
  memset(frame, 0, DISPLAY_FRAME_SIZE);

  format_camera(status, line);
  draw_row(frame, 0, dx, dy, camera_colors[shown_camera(status)], line);

  format_gps(status, line);
  draw_row(frame, 1, dx, dy, gps_colors[status->gps], line);

  format_satellites(status, line);
  draw_row(frame, 2, dx, dy, COLOR_BLACK, line);

  color_t age_color = COLOR_GOOD;
  if (!status->position_known || status->position_expired) {
    age_color = COLOR_OFF;
  } else if (status->gps <= DISPLAY_GPS_HOLD) {
    age_color = COLOR_WEAK;
  }
  format_age(status, line);
  draw_row(frame, 3, dx, dy, age_color, line);

  color_t battery_color = COLOR_UNKNOWN;
  if (status->battery_known) {
    // Same limits as the status LED.
    if (status->battery_percent > 50) {
      battery_color = COLOR_GOOD;
    } else if (status->battery_percent > 30) {
      battery_color = COLOR_WEAK;
    } else {
      battery_color = COLOR_OFF;
    }
  }
  format_battery(status, line);
  draw_row(frame, 4, dx, dy, battery_color, line);

  // WiFi switches off by design, so "off" is not a warning.
  format_wifi(status, line);
  draw_row(frame, 5, dx, dy, status->wifi_on ? COLOR_PAIRING : COLOR_UNKNOWN,
           line);
  draw_text(frame, TEXT_LEFT + dx, ADDRESS_TOP + dy, 1, status->wifi_address);
  if (status->hotspot_pass[0] != '\0') {
    snprintf(line, sizeof(line), "PASS %s", status->hotspot_pass);
    draw_text(frame, TEXT_LEFT + dx, PASS_TOP + dy, 1, line);
  }
}

#endif
#endif
