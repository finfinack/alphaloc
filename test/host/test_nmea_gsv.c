// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/nmea_gsv.c test/host/test_nmea_gsv.c -o /tmp/gsv_test
//   /tmp/gsv_test

#include <stdio.h>

#include "nmea_gsv.h"

static int s_failures;
static nmea_gsv_t s_gsv;

static void check(const char *name, int64_t now_us, int want_visible,
                  int want_strong) {
  uint8_t visible;
  uint8_t strong;
  nmea_gsv_get(&s_gsv, now_us, &visible, &strong);
  if (visible != want_visible || strong != want_strong) {
    printf("FAIL %s: %d visible, %d strong, want %d, %d\n", name, visible,
           strong, want_visible, want_strong);
    s_failures++;
  }
}

// The caller checks checksums, so these are placeholders.
static void feed(const char *line, int64_t now_us) {
  nmea_gsv_feed(&s_gsv, line, now_us);
}

int main(void) {
  const int64_t s = 1000000;
  check("nothing yet", 0, 0, 0);

  feed("$GPGSV,3,1,09,09,72,140,42,17,65,087,29,04,55,239,30,03,50,150,*00", s);
  feed("$GPGSV,3,2,09,19,38,059,,28,32,276,35,01,30,041,12,06,14,034,08*00", s);
  check("group not complete", s, 0, 0);
  feed("$GPGSV,3,3,09,22,10,170,31*00", s);
  check("one system", s, 9, 4);

  // The field after the satellites is the signal ID (NMEA 4.10 and later).
  feed("$GLGSV,1,1,02,65,40,100,33,66,20,200,20,1*00", 2 * s);
  check("two systems", 2 * s, 11, 5);
  feed("$BDGSV,1,1,01,19,40,100,45*00", 2 * s);
  check("BeiDou by its old name", 2 * s, 12, 6);
  feed("$GBGSV,1,1,01,19,40,100,10*00", 2 * s);
  check("and its new one", 2 * s, 12, 5);
  feed("$GIGSV,1,1,01,19,40,100,45*00", 2 * s);
  check("unknown system", 2 * s, 12, 5);

  // A lost sentence leaves the last complete group.
  feed("$GPGSV,3,1,04,09,72,140,42*00", 3 * s);
  feed("$GPGSV,3,3,04,22,10,170,31*00", 3 * s);
  check("lost sentence", 3 * s, 12, 5);
  feed("$GPGSV,2,2,04,22,10,170,31*00", 3 * s);
  check("no first sentence", 3 * s, 12, 5);

  feed("$GPGSV,1,1,00*00", 4 * s);
  check("no GPS satellites", 4 * s, 3, 1);
  check("GLONASS and BeiDou stopped", 18 * s, 0, 0);

  feed("$GPGSV,1,1,99,09,72,140,42*00", 20 * s);
  feed("$GPGSV,1,1,-1,09,72,140,42*00", 20 * s);
  feed("$GPGSV,1,1*00", 20 * s);
  feed("$GPGSV,0,0,04*00", 20 * s);
  feed("$GPGSV,999,1,04*00", 20 * s);
  feed("$GPGSV", 20 * s);
  check("not plausible", 20 * s, 0, 0);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
