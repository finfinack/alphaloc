// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/timezone.c test/host/test_timezone.c -o /tmp/tz_test
//   /tmp/tz_test

#include <stdio.h>
#include <string.h>

#include "timezone.h"

#define CET "CET-1CEST,M3.5.0,M10.5.0/3"
#define SYDNEY "AEST-10AEDT,M10.1.0,M4.1.0/3"

static int s_failures;

static void check_offsets(const char *rule, int year, int month, int day,
                          int hour, int minute, int std, int dst) {
  int16_t got_std = -1;
  int16_t got_dst = -1;
  if (!timezone_get_offsets(rule, year, month, day, hour, minute, &got_std,
                            &got_dst) ||
      got_std != std || got_dst != dst) {
    printf("FAIL %s %04d-%02d-%02d %02d:%02d UTC: got %d+%d, want %d+%d\n",
           rule, year, month, day, hour, minute, got_std, got_dst, std, dst);
    s_failures++;
  }
}

static void check_valid(const char *rule, bool want) {
  if (timezone_rule_valid(rule) != want) {
    printf("FAIL \"%s\" should be %s\n", rule ? rule : "(null)",
           want ? "valid" : "invalid");
    s_failures++;
  }
}

int main(void) {
  // Both changes in Central Europe happen at 01:00 UTC.
  check_offsets(CET, 2026, 12, 18, 12, 0, 60, 0);
  check_offsets(CET, 2026, 7, 1, 12, 0, 60, 60);
  check_offsets(CET, 2027, 3, 28, 0, 59, 60, 0);
  check_offsets(CET, 2027, 3, 28, 1, 0, 60, 60);
  check_offsets(CET, 2027, 10, 31, 0, 59, 60, 60);
  check_offsets(CET, 2027, 10, 31, 1, 0, 60, 0);
  check_offsets(CET, 2026, 12, 31, 23, 30, 60, 0);

  // Southern hemisphere: daylight saving spans New Year. Changes at 16:00 UTC.
  check_offsets(SYDNEY, 2026, 12, 31, 23, 0, 600, 60);
  check_offsets(SYDNEY, 2027, 1, 1, 0, 0, 600, 60);
  check_offsets(SYDNEY, 2027, 4, 3, 15, 59, 600, 60);
  check_offsets(SYDNEY, 2027, 4, 3, 16, 0, 600, 0);
  check_offsets(SYDNEY, 2027, 10, 2, 15, 59, 600, 0);
  check_offsets(SYDNEY, 2027, 10, 2, 16, 0, 600, 60);

  // West of Greenwich, half hours, and a 30 minute daylight saving offset.
  check_offsets("EST5EDT,M3.2.0,M11.1.0", 2027, 3, 14, 6, 59, -300, 0);
  check_offsets("EST5EDT,M3.2.0,M11.1.0", 2027, 3, 14, 7, 0, -300, 60);
  check_offsets("NST3:30NDT,M3.2.0,M11.1.0", 2027, 7, 1, 0, 0, -210, 60);
  check_offsets("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", 2027, 1, 1, 0, 0, 630,
                30);
  check_offsets("IST-5:30", 2027, 7, 1, 0, 0, 330, 0);
  check_offsets("UTC0", 2027, 7, 1, 0, 0, 0, 0);

  check_valid(CET, true);
  check_valid("<-04>4<-03>,M9.1.6/24,M4.1.6/24", true);
  const char *invalid[] = {
      NULL, "", "CET", "CE-1", "CET-25", "CET-1:60", "CET--1", "<+3-3",
      "CET-1CEST", "CET-1CEST,M3.5.0", "CET-1CEST,M3.5.0,M10.5.0/3x",
      "CET-1CEST,M0.5.0,M10.5.0", "CET-1CEST,M13.5.0,M10.5.0",
      "CET-1CEST,M3.6.0,M10.5.0", "CET-1CEST,M3.5.7,M10.5.0",
      "CET-1CEST,M3.5.0/168,M10.5.0", "CET-1CEST,J60,J300", "CET-0001",
      "CET-1 ", "Europe/Zurich", "\xC3\xA9t\xC3\xA9-1"};
  for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
    check_valid(invalid[i], false);
  }
  int16_t std;
  int16_t dst;
  if (timezone_get_offsets(CET, 2027, 2, 29, 0, 0, &std, &dst) ||
      timezone_get_offsets(CET, 1999, 1, 1, 0, 0, &std, &dst) ||
      timezone_get_offsets(CET, 2027, 13, 1, 0, 0, &std, &dst)) {
    printf("FAIL invalid date accepted\n");
    s_failures++;
  }

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
