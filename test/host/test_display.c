// Runs on the development machine, from the project root, once per display:
//   cc -Wall -Iinclude -DALPHALOC_DISPLAY_SSD1315=1 src/display_render.c \
//     test/host/test_display.c -o /tmp/display_test && /tmp/display_test
//   cc -Wall -Iinclude -DALPHALOC_DISPLAY_SSD1306=1 src/display_render.c \
//     test/host/test_display.c -o /tmp/display_test && /tmp/display_test
//   cc -Wall -Iinclude -DALPHALOC_DISPLAY_SSD1351=1 src/display_render.c \
//     test/host/test_display.c -o /tmp/display_test && /tmp/display_test
//
// With a file name as argument, it also writes the last screen as a PPM image.

#include <stdio.h>
#include <string.h>

#include "display.h"

static int s_failures;
static uint8_t s_frame[DISPLAY_FRAME_SIZE];

static int pixel(const uint8_t *frame, int x, int y) {
#if DISPLAY_BITS_PER_PIXEL == 1
  return (frame[(y / 8) * DISPLAY_WIDTH + x] >> (y % 8)) & 1;
#else
  uint8_t byte = frame[(y * DISPLAY_WIDTH + x) / 2];
  return x % 2 == 0 ? byte >> 4 : byte & 0x0F;
#endif
}

static int count_lit(const uint8_t *frame) {
  int lit = 0;
  for (int y = 0; y < DISPLAY_HEIGHT; ++y) {
    for (int x = 0; x < DISPLAY_WIDTH; ++x) {
      lit += pixel(frame, x, y) != 0;
    }
  }
  return lit;
}

// Moving the picture must not push any pixel off the screen.
static void check_shift(const char *name, const display_status_t *status) {
  display_render_status(status, 0, 0, s_frame);
  int want = count_lit(s_frame);
  if (want == 0) {
    printf("FAIL %s: empty screen\n", name);
    s_failures++;
  }
#if ALPHALOC_DISPLAY_SSD1351
  const int max_dy = 3;
#else
  const int max_dy = 1;
#endif
  for (int dy = 0; dy <= max_dy; ++dy) {
    for (int dx = 0; dx <= 3; ++dx) {
      display_render_status(status, dx, dy, s_frame);
      int got = count_lit(s_frame);
      if (got != want) {
        printf("FAIL %s moved by %d,%d: %d pixels, want %d\n", name, dx, dy,
               got, want);
        s_failures++;
      }
    }
  }
}

static void check_differs(const char *name, const display_status_t *a,
                          const display_status_t *b) {
  static uint8_t other[DISPLAY_FRAME_SIZE];
  display_render_status(a, 0, 0, s_frame);
  display_render_status(b, 0, 0, other);
  if (memcmp(s_frame, other, sizeof(other)) == 0) {
    printf("FAIL %s: both screens are the same\n", name);
    s_failures++;
  }
}

static void write_ppm(const char *path) {
  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    perror(path);
    s_failures++;
    return;
  }
  fprintf(f, "P6\n%d %d\n255\n", DISPLAY_WIDTH, DISPLAY_HEIGHT);
  for (int y = 0; y < DISPLAY_HEIGHT; ++y) {
    for (int x = 0; x < DISPLAY_WIDTH; ++x) {
      uint16_t c = display_status_palette[pixel(s_frame, x, y)];
      fputc((c >> 11) << 3, f);
      fputc(((c >> 5) & 0x3F) << 2, f);
      fputc((c & 0x1F) << 3, f);
    }
  }
  fclose(f);
}

int main(int argc, char **argv) {
  // The longest text on every line.
  display_status_t widest = {
      .camera = DISPLAY_CAMERA_PAIR,
      .gps = DISPLAY_GPS_WEAK,
      .satellites = 64,
      .position_known = true,
      .position_age_s = 999,
      .battery_known = true,
      .battery_percent = 100,
  };
  check_shift("widest", &widest);

  display_status_t lost = widest;
  lost.gps = DISPLAY_GPS_NONE;
  lost.position_age_s = UINT32_MAX;
  check_shift("lost", &lost);

  display_status_t held = widest;
  held.camera = DISPLAY_CAMERA_IDLE;
  held.gps = DISPLAY_GPS_HOLD;
  check_shift("held", &held);

  display_status_t searching = {.visible = 64, .strong = 12};
  check_shift("searching", &searching);
  display_status_t searching_more = searching;
  searching_more.strong = 8;
  check_differs("strong satellites", &searching, &searching_more);
  searching_more = searching;
  searching_more.visible = 63;
  check_differs("visible satellites", &searching, &searching_more);

  // The 64x32 display shows the age instead of the satellites.
  display_status_t held_longer = held;
  held_longer.position_age_s = 100;
  check_differs("held age", &held, &held_longer);

  display_status_t empty = {0};
  check_shift("empty", &empty);
  display_status_t usb = empty;
  usb.usb_power = true;
  check_shift("usb", &usb);
  check_differs("usb", &empty, &usb);

  for (int camera = DISPLAY_CAMERA_OFF; camera < DISPLAY_CAMERA_OK; ++camera) {
    display_status_t a = widest;
    display_status_t b = widest;
    a.camera = (display_camera_t)camera;
    b.camera = (display_camera_t)(camera + 1);
    check_differs("camera", &a, &b);
  }
  for (int gps = DISPLAY_GPS_NONE; gps < DISPLAY_GPS_FAKE; ++gps) {
    display_status_t a = widest;
    display_status_t b = widest;
    a.gps = (display_gps_t)gps;
    b.gps = (display_gps_t)(gps + 1);
    check_differs("gps", &a, &b);
  }
  // Two cameras take turns on one line.
  display_status_t two = widest;
  two.two_cameras = true;
  two.camera_2 = DISPLAY_CAMERA_PAIR;
  check_shift("first of two cameras", &two);
  check_differs("camera number", &widest, &two);
  display_status_t second = two;
  second.alternate = true;
  check_shift("second of two cameras", &second);
  check_differs("cameras take turns", &two, &second);
  display_status_t second_off = second;
  second_off.camera_2 = DISPLAY_CAMERA_OFF;
  check_differs("second camera status", &second, &second_off);
  display_status_t wifi = widest;
  wifi.wifi_on = true;
  check_shift("wifi", &wifi);
  check_differs("wifi", &widest, &wifi);
  strcpy(wifi.wifi_address, "255.255.255.255");
  check_shift("wifi address", &wifi);
  display_status_t hotspot = wifi;
  strcpy(hotspot.wifi_address, "192.168.4.1");
  strcpy(hotspot.hotspot_pass, "mwmwmwmwmwmw");
  hotspot.alternate = true;
  check_shift("hotspot", &hotspot);
#if !ALPHALOC_DISPLAY_SSD1315
  display_status_t no_address = wifi;
  no_address.wifi_address[0] = '\0';
  check_differs("wifi address", &wifi, &no_address);

  // Every character of a generated password needs its own glyph.
  static const char chars[] = "abcdefghijkmnpqrstuvwxyz23456789";
  for (const char *a = chars; *a != '\0'; ++a) {
    display_status_t first = hotspot;
    display_status_t second = hotspot;
    snprintf(first.hotspot_pass, sizeof(first.hotspot_pass), "%c", *a);
    strcpy(second.hotspot_pass, " "); // Nothing is drawn for a space.
    check_differs("password character", &first, &second);
    for (const char *b = a + 1; *b != '\0'; ++b) {
      snprintf(second.hotspot_pass, sizeof(second.hotspot_pass), "%c", *b);
      check_differs("password characters", &first, &second);
    }
  }
#endif

  if (argc > 1) {
    display_status_t typical = {
        .camera = DISPLAY_CAMERA_OK,
        .gps = DISPLAY_GPS_WEAK,
        .satellites = 12,
        .position_known = true,
        .position_age_s = 1,
        .battery_known = true,
        .battery_percent = 84,
        .wifi_on = true,
        .wifi_address = "192.168.4.1",
        .hotspot_pass = "abcdefghijkm",
        .alternate = true,
    };
    display_render_status(&typical, 0, 0, s_frame);
    write_ppm(argv[1]);
  }

  if (s_failures > 0) {
    printf("%d failed\n", s_failures);
    return 1;
  }
  printf("ok\n");
  return 0;
}
