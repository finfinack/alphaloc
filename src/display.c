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
static bool s_failed;

static void draw(const uint8_t *frame, const uint16_t *palette) {
  bool ok = display_panel_draw(frame, palette);
  if (!ok && !s_failed) {
    ESP_LOGW(TAG, "Display update failed");
  }
  s_failed = !ok;
}

bool display_init(void) {
  if (!display_panel_init()) {
    ESP_LOGW(TAG, "Display not available");
    return false;
  }
  // The panel memory is random after power-on, so fill it before switching on.
  display_show_boot(true);
  if (!display_panel_on()) {
    ESP_LOGW(TAG, "Display switch-on failed");
    return false;
  }
  return true;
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

void display_show_status(const display_status_t *status) {
  int64_t now = esp_timer_get_time();
  if (s_last_change_us == 0 || status->camera != s_last_status.camera ||
      status->gps != s_last_status.gps ||
      status->position_expired != s_last_status.position_expired ||
      status->wifi_on != s_last_status.wifi_on ||
      strcmp(status->wifi_address, s_last_status.wifi_address) != 0) {
    s_last_change_us = now;
  }
  s_last_status = *status;

  bool dim = now - s_last_change_us > BRIGHT_US;
  if (dim != s_dim && display_panel_set_dim(dim)) {
    s_dim = dim;
  }

  int step = (int)((now / SHIFT_INTERVAL_US) % (SHIFT_STEPS_X * SHIFT_STEPS_Y));
  display_render_status(status, step % SHIFT_STEPS_X, step / SHIFT_STEPS_X,
                        s_frame);
  draw(s_frame, display_status_palette);
}

#endif
