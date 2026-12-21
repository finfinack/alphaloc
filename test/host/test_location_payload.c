// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/location_payload.c test/host/test_location_payload.c \
//     -lm -o /tmp/payload_test && /tmp/payload_test

#include <stdio.h>
#include <string.h>

#include "location_payload.h"

static int s_failures;

static void check_bytes(const char *name, const uint8_t *got,
                        const uint8_t *want, size_t len) {
  if (memcmp(got, want, len) != 0) {
    printf("FAIL %s:", name);
    for (size_t i = 0; i < len; ++i) {
      printf(" %02X", got[i]);
    }
    printf("\n");
    s_failures++;
  }
}

static void check_refused(const char *name, const gps_fix_t *fix) {
  uint8_t out[LOCATION_PAYLOAD_MAX];
  size_t len = 0;
  if (location_payload_build(fix, true, 0, 0, out, &len)) {
    printf("FAIL %s: payload built\n", name);
    s_failures++;
  }
}

int main(void) {
  const gps_fix_t fix = {
      .lat_deg = 48.1371540,
      .lon_deg = -11.5761240,
      .valid = true,
      .time_valid = true,
      .year = 2027,
      .month = 3,
      .day = 5,
      .hour = 23,
      .minute = 59,
      .second = 58,
  };
  uint8_t out[LOCATION_PAYLOAD_MAX];
  size_t len = 0;

  // 481371540 = 0x1CB12594, -115761240 = 0xF9199FA8, 2027 = 0x07EB
  static const uint8_t position_and_time[] = {
      0x1C, 0xB1, 0x25, 0x94, 0xF9, 0x19, 0x9F, 0xA8,
      0x07, 0xEB, 3,    5,    23,   59,   58};
  static const uint8_t zeros[LOCATION_PAYLOAD_MAX] = {0};

  if (!location_payload_build(&fix, true, 60, -60, out, &len) || len != 95) {
    printf("FAIL with offsets: length %zu\n", len);
    s_failures++;
  }
  static const uint8_t header[] = {0x00, 0x5D, 0x08, 0x02, 0xFC, 0x03,
                                   0x00, 0x00, 0x10, 0x10, 0x10};
  check_bytes("header", out, header, sizeof(header));
  check_bytes("position and time", out + 11, position_and_time,
              sizeof(position_and_time));
  check_bytes("padding", out + 26, zeros, 91 - 26);
  // Offsets in minutes, two's complement.
  static const uint8_t offsets[] = {0x00, 0x3C, 0xFF, 0xC4};
  check_bytes("offsets", out + 91, offsets, sizeof(offsets));

  if (!location_payload_build(&fix, false, 60, 60, out, &len) || len != 91) {
    printf("FAIL without offsets: length %zu\n", len);
    s_failures++;
  }
  static const uint8_t short_header[] = {0x00, 0x59, 0x08, 0x02, 0xFC, 0x00,
                                         0x00, 0x00, 0x10, 0x10, 0x10};
  check_bytes("header without offsets", out, short_header,
              sizeof(short_header));
  check_bytes("position and time without offsets", out + 11, position_and_time,
              sizeof(position_and_time));

  gps_fix_t bad = fix;
  bad.valid = false;
  check_refused("no position", &bad);
  bad = fix;
  bad.time_valid = false;
  check_refused("no time", &bad);
  bad = fix;
  bad.year = 0;
  check_refused("no date", &bad);
  check_refused("no fix", NULL);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
