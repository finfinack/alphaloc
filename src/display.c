#include "display.h"

#if ALPHALOC_DISPLAY

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

#if ALPHALOC_DISPLAY_SSD1351
#include "boot_128x128.h"
#else
#include "boot_64x32.h"
#endif

#define BRIGHT_US 60000000LL
// Set up the display again after this many failed updates in a row.
#define FAILURES_MAX 3
#define RETRY_US 10000000LL
#define SHIFT_INTERVAL_US 60000000LL
// Free space around the text, see display_render_status().
#define SHIFT_STEPS_X 4
#if ALPHALOC_DISPLAY_SSD1351
#define SHIFT_STEPS_Y 4
#else
#define SHIFT_STEPS_Y 2
#endif

static const char *TAG = "display";

static uint8_t s_frame[DISPLAY_FRAME_SIZE];
static display_status_t s_last_status;
static int64_t s_last_change_us;
static bool s_dim;
static bool s_on;
static uint8_t s_failures; // In a row, at most FAILURES_MAX.
static int64_t s_next_start_us;

static bool draw(const uint8_t *frame, const uint16_t *palette) {
  if (display_panel_draw(frame, palette)) {
    s_failures = 0;
    return true;
  }
  if (s_failures == 0) {
    ESP_LOGW(TAG, "Display update failed");
  }
  if (s_failures < FAILURES_MAX) {
    s_failures++;
  }
  return false;
}

bool display_init(void) {
  if (!display_panel_init()) {
    ESP_LOGW(TAG, "Display not available");
    return false;
  }
  // The panel memory is random after power-on, so fill it before switching on.
  display_show_boot(true);
  s_on = display_panel_set_on(true);
  if (!s_on) {
    ESP_LOGW(TAG, "Display switch-on failed");
  }
  return s_on;
}

void display_show_boot(bool dot_on) {
#if ALPHALOC_DISPLAY_SSD1351
  uint16_t palette[16];
  memcpy(palette, boot_128x128_palette, sizeof(palette));
  if (!dot_on) {
    memset(&palette[8], 0, 8 * sizeof(palette[0])); // Entries 8-15 are the dot.
  }
  draw(boot_128x128, palette);
#else
  // The logo is 64 pixels wide; wider displays show it in the middle.
  const uint8_t *logo = dot_on ? boot_64x32_dot_on : boot_64x32_dot_off;
  memset(s_frame, 0, sizeof(s_frame));
  for (int page = 0; page < DISPLAY_HEIGHT / 8; ++page) {
    memcpy(&s_frame[page * DISPLAY_WIDTH + (DISPLAY_WIDTH - 64) / 2],
           &logo[page * 64], 64);
  }
  draw(s_frame, NULL);
#endif
}

// Sets up the panel again and shows s_frame. It may have lost its settings in a
// fault, which the RGB panel cannot report, so this also ends an off period.
static void restart_panel(int64_t now) {
  if (now < s_next_start_us) {
    return;
  }
  s_next_start_us = now + RETRY_US;
  s_dim = false; // The setup makes it bright.
  s_on = display_panel_init() && draw(s_frame, display_status_palette) &&
         display_panel_set_on(true);
}

void display_wake(void) { s_last_change_us = esp_timer_get_time(); }

void display_show_status(const display_status_t *status, uint32_t off_after_s) {
  int64_t now = esp_timer_get_time();
  if (s_last_change_us == 0 || status->camera != s_last_status.camera ||
      status->two_cameras != s_last_status.two_cameras ||
      status->camera_2 != s_last_status.camera_2 ||
      status->gps != s_last_status.gps ||
      status->position_expired != s_last_status.position_expired ||
      status->wifi_on != s_last_status.wifi_on ||
      strcmp(status->wifi_address, s_last_status.wifi_address) != 0) {
    s_last_change_us = now;
  }
  s_last_status = *status;

  if (off_after_s > 0 && !status->wifi_on &&
      now - s_last_change_us > off_after_s * 1000000LL) {
    if (s_on && display_panel_set_on(false)) {
      s_on = false;
      s_next_start_us = 0;
    }
    return;
  }

  int step = (int)((now / SHIFT_INTERVAL_US) % (SHIFT_STEPS_X * SHIFT_STEPS_Y));
  display_render_status(status, step % SHIFT_STEPS_X, step / SHIFT_STEPS_X,
                        s_frame);
  if (!s_on) {
    restart_panel(now);
    return;
  }
  bool dim = now - s_last_change_us > BRIGHT_US;
  if (dim != s_dim && display_panel_set_dim(dim)) {
    s_dim = dim;
  }
  if (!draw(s_frame, display_status_palette) && s_failures >= FAILURES_MAX) {
    s_on = false;
  }
}

#endif
