// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/battery_low.c test/host/test_battery_low.c \
//     -o /tmp/battery_low_test
//   /tmp/battery_low_test

#include <stdio.h>

#include "battery_low.h"

static int s_failures;

static const battery_status_t FULL = {.valid = true, .voltage_v = 4.1f};
static const battery_status_t AT_LIMIT = {.valid = true, .voltage_v = 3.41f};
static const battery_status_t LOW = {.valid = true, .voltage_v = 3.39f};
static const battery_status_t USB = {.usb_power = true, .voltage_v = 4.25f};
static const battery_status_t FAILED = {0};

static void check(const char *name, const battery_status_t *const *readings,
                  size_t count, bool want) {
  uint8_t low = 0;
  bool got = false;
  for (size_t i = 0; i < count; ++i) {
    got = battery_low_confirmed(readings[i], &low);
  }
  if (got != want) {
    printf("FAIL %s: got %d, want %d\n", name, got, want);
    s_failures++;
  }
}

#define CHECK(name, want, ...)                                                 \
  do {                                                                         \
    const battery_status_t *const r[] = {__VA_ARGS__};                         \
    check(name, r, sizeof(r) / sizeof(r[0]), want);                            \
  } while (0)

int main(void) {
  CHECK("full", false, &FULL, &FULL, &FULL);
  CHECK("above the limit", false, &AT_LIMIT, &AT_LIMIT, &AT_LIMIT);
  CHECK("two low", false, &LOW, &LOW);
  CHECK("three low", true, &LOW, &LOW, &LOW);
  CHECK("stays low", true, &LOW, &LOW, &LOW, &LOW, &LOW);
  CHECK("recovered in between", false, &LOW, &LOW, &FULL, &LOW, &LOW);
  CHECK("USB in between", false, &LOW, &LOW, &USB, &LOW, &LOW);
  CHECK("failed reading in between", true, &LOW, &LOW, &FAILED, &LOW);
  // Also without a gauge.
  CHECK("only failed readings", false, &FAILED, &FAILED, &FAILED, &FAILED);
  CHECK("only USB", false, &USB, &USB, &USB, &USB);

  if (battery_is_low(&FULL) || battery_is_low(&USB) || battery_is_low(&FAILED) ||
      !battery_is_low(&LOW)) {
    printf("FAIL battery_is_low\n");
    s_failures++;
  }

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
