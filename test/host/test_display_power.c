// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude -Itest/host/stubs -DALPHALOC_DISPLAY_SSD1306=1 \
//     src/display.c src/display_render.c test/host/test_display_power.c \
//     -o /tmp/display_power_test
//   /tmp/display_power_test

#include <stdio.h>

#include "display.h"
#include "esp_timer.h"

static int s_failures;
static int64_t s_now_us = 1000000;

// The panel.
static bool s_answers = true;
static bool s_lit;
static bool s_set_up;
static bool s_panel_dim;
static int s_inits;

int64_t esp_timer_get_time(void) { return s_now_us; }

bool display_panel_init(void) {
  s_inits++;
  if (!s_answers) {
    return false;
  }
  s_set_up = true;
  s_lit = false;
  s_panel_dim = false;
  return true;
}

bool display_panel_draw(const uint8_t frame[DISPLAY_FRAME_SIZE],
                        const uint16_t palette[16]) {
  (void)frame;
  (void)palette;
  return s_answers;
}

bool display_panel_set_on(bool on) {
  if (s_answers) {
    s_lit = on;
  }
  return s_answers;
}

bool display_panel_set_dim(bool dim) {
  if (s_answers) {
    s_panel_dim = dim;
  }
  return s_answers;
}

static uint32_t s_off_after_s = 300;

static void run(const display_status_t *status, int seconds) {
  for (int i = 0; i < seconds; ++i) {
    s_now_us += 1000000;
    display_show_status(status, s_off_after_s);
  }
}

static void check(const char *name, bool lit, bool dim, int inits) {
  bool usable = s_lit && s_set_up;
  if (usable != lit || (lit && s_panel_dim != dim) || s_inits != inits) {
    printf("FAIL %s: lit %d dim %d inits %d, want %d %d %d\n", name, usable,
           s_panel_dim, s_inits, lit, dim, inits);
    s_failures++;
  }
}

int main(void) {
  display_status_t status = {0};
  if (!display_init()) {
    printf("FAIL init\n");
    s_failures++;
  }
  run(&status, 30);
  check("bright at first", true, false, 1);
  run(&status, 60);
  check("dim after a minute", true, true, 1);
  run(&status, 300);
  check("off after five minutes", false, false, 1);

  status.gps = DISPLAY_GPS_OK;
  run(&status, 1);
  check("on again at once after a change", true, false, 2);

  status.wifi_on = true;
  run(&status, 1000);
  check("stays on with WiFi", true, true, 2);
  status.wifi_on = false;
  run(&status, 10);
  check("bright after WiFi went off", true, false, 2);

  run(&status, 300);
  check("off before the second camera changes", false, false, 2);
  status.two_cameras = true;
  status.camera_2 = DISPLAY_CAMERA_OK;
  run(&status, 1);
  check("on when the second camera changes", true, false, 3);
  // Taking turns on the display is not a change.
  for (int i = 0; i < 400; ++i) {
    status.alternate = !status.alternate;
    run(&status, 1);
  }
  check("off while the cameras take turns", false, false, 3);
  status.two_cameras = false;
  run(&status, 10);
  check("on for the setting", true, false, 4);

  // The panel loses power for a while.
  s_answers = false;
  s_lit = false;
  s_set_up = false;
  run(&status, 25);
  int attempts = s_inits - 4;
  if (attempts < 2 || attempts > 3) {
    printf("FAIL %d attempts in 25 s\n", attempts);
    s_failures++;
  }
  s_answers = true;
  run(&status, 11);
  check("recovers after a fault", true, false, 4 + attempts + 1);
  run(&status, 60);
  check("dims after a fault", true, true, 4 + attempts + 1);

  // One failed update is not a fault.
  s_answers = false;
  run(&status, 1);
  s_answers = true;
  run(&status, 5);
  check("one failed update", true, true, 4 + attempts + 1);

  // A button.
  int inits_before = s_inits;
  run(&status, 300);
  check("off again", false, false, inits_before);
  display_wake();
  run(&status, 1);
  check("on after a button press", true, false, inits_before + 1);
  run(&status, 60);
  check("dims after a button press", true, true, inits_before + 1);
  display_wake();
  run(&status, 1);
  check("bright after a button press", true, false, inits_before + 1);
  run(&status, 60);

  // The setting applies at once.
  int inits = s_inits;
  s_off_after_s = 0;
  run(&status, 1000);
  check("never off", true, true, inits);
  s_off_after_s = 30;
  run(&status, 1);
  check("off with a shorter time", false, false, inits);
  s_off_after_s = 0;
  run(&status, 2);
  check("on again without a limit", true, true, inits + 1);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
