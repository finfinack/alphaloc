// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/gps_parse.c test/host/test_gps_parse.c -lm \
//     -o /tmp/gps_parse_test && /tmp/gps_parse_test

#include <math.h>
#include <stdio.h>

#include "gps_parse.h"

static int s_failures;

static void check_deg(const char *value, const char *hemisphere, bool latitude,
                      double want) {
  double got = 0.0;
  if (!gps_parse_deg_min(value, hemisphere, latitude, &got) ||
      fabs(got - want) > 1e-9) {
    printf("FAIL %s,%s: got %.9f, want %.9f\n", value, hemisphere, got, want);
    s_failures++;
  }
}

static void check_deg_invalid(const char *value, const char *hemisphere,
                              bool latitude) {
  double got = 0.0;
  if (gps_parse_deg_min(value, hemisphere, latitude, &got)) {
    printf("FAIL %s,%s accepted as %f\n", value ? value : "(null)",
           hemisphere ? hemisphere : "(null)", got);
    s_failures++;
  }
}

static void check_date(int year, int month, int day, int want_year,
                       int want_month, int want_day) {
  gps_fix_t fix = {0};
  if (!gps_parse_set_date(&fix, year, month, day) || fix.year != want_year ||
      fix.month != want_month || fix.day != want_day) {
    printf("FAIL date %04d-%02d-%02d: got %04u-%02u-%02u, want "
           "%04d-%02d-%02d\n",
           year, month, day, fix.year, fix.month, fix.day, want_year,
           want_month, want_day);
    s_failures++;
  }
}

static void check_date_invalid(int year, int month, int day) {
  gps_fix_t fix = {.year = 2027, .month = 5, .day = 6};
  if (gps_parse_set_date(&fix, year, month, day) || fix.year != 2027 ||
      fix.month != 5 || fix.day != 6) {
    printf("FAIL date %04d-%02d-%02d accepted or fix changed\n", year, month,
           day);
    s_failures++;
  }
}

static void check_advance(gps_fix_t fix, uint32_t seconds, int year, int month,
                          int day, int hour, int minute, int second) {
  gps_fix_advance_time(&fix, seconds);
  if (fix.year != year || fix.month != month || fix.day != day ||
      fix.hour != hour || fix.minute != minute || fix.second != second) {
    printf("FAIL advance by %u: got %04u-%02u-%02u %02u:%02u:%02u\n",
           (unsigned)seconds, fix.year, fix.month, fix.day, fix.hour,
           fix.minute, fix.second);
    s_failures++;
  }
}

int main(void) {
  check_deg("4807.038", "N", true, 48.0 + 7.038 / 60.0);
  check_deg("01131.000", "E", false, 11.0 + 31.0 / 60.0);
  check_deg("3352.1280", "S", true, -(33.0 + 52.128 / 60.0));
  check_deg("07400.0000", "W", false, -74.0);
  check_deg("9000.0000", "N", true, 90.0);
  check_deg("18000.0000", "W", false, -180.0);
  check_deg("0000.0000", "N", true, 0.0);

  // Out of range, malformed, or forms that strtod() would accept.
  const char *const invalid[] = {
      "", "9000.0001", "4860.0000", "-4807.038", "+4807.038", "nan", "NAN",
      "inf", "0x1A", "1e3", "4807.03.8", ".5", "4807,038", " 4807.038",
      "48070000000000000.0"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    check_deg_invalid(invalid[i], "N", true);
  }
  check_deg_invalid("18000.0001", "E", false);
  check_deg_invalid(NULL, "N", true);
  check_deg_invalid("4807.038", "E", true);
  check_deg_invalid("01131.000", "N", false);
  check_deg_invalid("4807.038", "", true);
  check_deg_invalid("4807.038", "NN", true);
  check_deg_invalid("4807.038", NULL, true);

  check_date(2027, 2, 28, 2027, 2, 28);
  check_date(2028, 2, 29, 2028, 2, 29);
  check_date(2045, 12, 31, 2045, 12, 31);
  // 1024 weeks later.
  check_date(2007, 5, 22, 2027, 1, 5);
  check_date_invalid(2027, 2, 29);
  check_date_invalid(2027, 13, 1);
  check_date_invalid(2027, 0, 1);
  check_date_invalid(2027, 4, 31);
  check_date_invalid(2046, 1, 1);
  check_date_invalid(2099, 12, 31);
  // Two rollovers back is not a rollover but a wrong date.
  check_date_invalid(2000, 1, 1);
  check_date_invalid(2006, 1, 1);

  gps_fix_t fix = {.time_valid = true,
                   .year = 2027,
                   .month = 12,
                   .day = 31,
                   .hour = 23,
                   .minute = 59,
                   .second = 30};
  check_advance(fix, 0, 2027, 12, 31, 23, 59, 30);
  check_advance(fix, 29, 2027, 12, 31, 23, 59, 59);
  check_advance(fix, 30, 2028, 1, 1, 0, 0, 0);
  check_advance(fix, 86400, 2028, 1, 1, 23, 59, 30);
  gps_fix_t leap = fix;
  leap.year = 2028;
  leap.month = 2;
  leap.day = 28;
  check_advance(leap, 30, 2028, 2, 29, 0, 0, 0);
  gps_fix_t no_time = fix;
  no_time.time_valid = false;
  check_advance(no_time, 30, 2027, 12, 31, 23, 59, 30);

  gps_fix_t held = {.valid = true, .last_fix_time_us = 1000000};
  const int64_t now = 1000000 + 300LL * 1000000;
  if (!gps_fix_usable(&held, now, 300) || gps_fix_usable(&held, now + 1, 300) ||
      gps_fix_usable(&held, 999999, 300)) {
    printf("FAIL usable at the age limit or before the fix\n");
    s_failures++;
  }
  held.valid = false;
  if (gps_fix_usable(&held, 1000000, 300) || gps_fix_usable(NULL, 0, 300)) {
    printf("FAIL usable without a position\n");
    s_failures++;
  }

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
