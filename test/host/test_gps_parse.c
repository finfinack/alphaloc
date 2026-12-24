// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/gps_parse.c src/nmea_gsa.c src/nmea_gsv.c \
//     test/host/test_gps_parse.c -lm -o /tmp/gps_parse_test
//   /tmp/gps_parse_test

#include <math.h>
#include <stdio.h>

#include "config.h"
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

static void check_build_time(const char *date, const char *time, bool want,
                             int year, int month, int day) {
  gps_fix_t fix = {0};
  bool got = gps_parse_build_time(&fix, date, time);
  if (got != want || fix.time_valid != want ||
      (want && (fix.year != year || fix.month != month || fix.day != day))) {
    printf("FAIL build time %s %s\n", date, time);
    s_failures++;
  }
}

static void check_unix_time(int year, int month, int day, int hour, int minute,
                            int second, uint32_t want) {
  gps_fix_t fix = {.time_valid = want != 0,
                   .year = (uint16_t)year,
                   .month = (uint8_t)month,
                   .day = (uint8_t)day,
                   .hour = (uint8_t)hour,
                   .minute = (uint8_t)minute,
                   .second = (uint8_t)second};
  uint32_t got = gps_fix_unix_time(&fix);
  if (got != want) {
    printf("FAIL unix time of %04d-%02d-%02d: got %u, want %u\n", year, month,
           day, (unsigned)got, (unsigned)want);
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

static gps_state_t s_state;
static int64_t s_now;

// Adds "$" and the checksum. Returns what gps_state_feed() returns.
static bool feed(const char *body) {
  char line[GPS_LINE_MAX];
  unsigned checksum = 0;
  for (const char *p = body; *p != '\0'; ++p) {
    checksum ^= (unsigned char)*p;
  }
  snprintf(line, sizeof(line), "$%s*%02X", body, checksum);
  return gps_state_feed(&s_state, line, s_now);
}

// One sentence of the given second. The latitude is 48 degrees and lat_min.
static bool rmc(int second, int lat_min) {
  char body[GPS_LINE_MAX];
  snprintf(body, sizeof(body),
           "GPRMC,1200%02d.000,A,48%02d.0000,N,01131.0000,E,0.1,0.0,050327,,,A",
           second, lat_min);
  return feed(body);
}

static bool gga(int second, int quality, int satellites) {
  char body[GPS_LINE_MAX];
  snprintf(body, sizeof(body),
           "GPGGA,1200%02d.000,4800.0000,N,01131.0000,E,%d,%d,0.9,500,M,47,M,,",
           second, quality, satellites);
  return feed(body);
}

static void check_state(const char *name, bool lock, bool weak, int lat_min,
                        int64_t age_us) {
  gps_status_t status;
  gps_state_get_status(&s_state, s_now, &status);
  double want_lat = lat_min < 0 ? 0.0 : 48.0 + lat_min / 60.0;
  if (status.has_lock != lock || status.weak_fix != weak ||
      fabs(s_state.fix.lat_deg - want_lat) > 1e-9 ||
      (lat_min >= 0 && s_now - s_state.fix.last_fix_time_us != age_us)) {
    printf("FAIL %s: lock=%d weak=%d lat=%f age=%lld\n", name, status.has_lock,
           status.weak_fix, s_state.fix.lat_deg,
           (long long)(s_now - s_state.fix.last_fix_time_us));
    s_failures++;
  }
}

static void check(const char *name, bool ok) {
  if (!ok) {
    printf("FAIL %s\n", name);
    s_failures++;
  }
}

static void start(void) {
  gps_state_init(&s_state);
  s_now = 100000000;
}

static void test_state(void) {
  const int64_t s = 1000000;

  // GGA before RMC, as MediaTek receivers send them.
  start();
  check("no lock from GGA alone", !gga(1, 1, 8));
  check_state("GGA only", false, false, -1, 0);
  check("first lock is reported", rmc(1, 1));
  check_state("GGA first", true, false, 1, 0);
  s_now += s;
  gga(2, 1, 8);
  check("a lasting lock is not reported", !rmc(2, 2));
  check_state("GGA first, next", true, false, 2, 0);

  // RMC before GGA, as u-blox receivers send them.
  start();
  check("RMC waits for GGA", !rmc(1, 1));
  check_state("RMC only", false, false, -1, 0);
  check("GGA completes RMC", gga(1, 1, 8));
  check_state("RMC first", true, false, 1, 0);
  s_now += s;
  rmc(2, 2);
  gga(2, 1, 3);
  check_state("weak fix keeps the good position and its time", true, true, 1,
              s);
  s_now += 9 * s;
  rmc(11, 3);
  gga(11, 1, 3);
  check_state("weak fix after the hold", true, true, 3, 0);

  // The quality of another second does not count.
  start();
  gga(1, 1, 8);
  rmc(1, 1);
  s_now += 20 * s;
  rmc(21, 2);
  check_state("GGA lost", false, false, 1, 20 * s);
  s_now += s;
  check("lock without GGA is reported", rmc(22, 3));
  check_state("weak without GGA", true, true, 2, s);

  // Loss of lock keeps the position.
  start();
  gga(1, 1, 8);
  rmc(1, 1);
  s_now += s;
  gga(2, 0, 0);
  feed("GPRMC,120002.000,V,,,,,,,050327,,,N");
  check_state("lock lost", false, false, 1, s);
  s_now += s;
  gga(3, 1, 8);
  check("regained lock is reported", rmc(3, 2));
  check_state("lock regained", true, false, 2, 0);
  // Extrapolated positions are not used.
  s_now += s;
  gga(4, 6, 0);
  rmc(4, 3);
  check_state("estimated", false, false, 2, s);

  // A receiver that stops sending.
  start();
  gga(1, 1, 8);
  rmc(1, 1);
  s_now += 5 * s;
  check_state("short silence", true, false, 1, 5 * s);
  s_now += 1;
  check_state("silence", false, false, 1, 5 * s + 1);
  gga(7, 1, 8);
  check("lock after silence is reported", rmc(7, 2));

  // Corrupt sentences change nothing.
  start();
  gga(1, 1, 8);
  rmc(1, 1);
  gps_state_feed(&s_state, "$GPRMC,120002.000,V,,,,,,,050327,,,N*00", s_now);
  gps_state_feed(&s_state, "$GPRMC", s_now);
  gps_state_feed(&s_state, "$", s_now);
  gps_state_feed(&s_state, "", s_now);
  feed("");
  feed("GPRMC,");
  feed("GPGGA,120001.000,,,,,x,8,0.9");
  check_state("truncated RMC ends the lock", false, false, 1, 0);

  // Wait for a dated position before reporting the first lock.
  start();
  gga(1, 1, 8);
  check("no lock without a date",
        !feed("GPRMC,120001.000,A,4801.0000,N,01131.0000,E,0.1,0.0,,,,A"));
  check_state("no date", false, false, -1, 0);
  check("no date, no saved position", !s_state.fix.valid);
  s_now += s;
  gga(2, 1, 8);
  check("first dated position reported", rmc(2, 2));
  check_state("date arrived", true, false, 2, 0);
  s_now += s;
  gga(3, 1, 8);
  check("dated position reported once", !rmc(3, 3));

  // Missing, malformed and implausible dates must not replace a usable fix.
  static const char *const bad_dates[] = {
      "", "05039", "0503+9", "310427", "060180", "010146"};
  for (size_t i = 0; i < sizeof(bad_dates) / sizeof(bad_dates[0]); ++i) {
    char body[GPS_LINE_MAX];
    snprintf(body, sizeof(body),
             "GPRMC,120002.000,A,4802.0000,N,01131.0000,E,0.1,0.0,%s,,,A",
             bad_dates[i]);
    start();
    gga(1, 1, 8);
    rmc(1, 1);
    s_now += s;
    gga(2, 1, 8);
    check("date lost, no lock event", !feed(body));
    check_state("date lost", false, false, 1, s);
    check("date lost, time kept", s_state.fix.time_valid);
    s_now += s;
    gga(3, 1, 8);
    check("date back, lock reported", rmc(3, 3));
    check_state("date back", true, false, 3, 0);
  }

  start();
  feed("GNGSA,A,3,70,71,,,,,,,,,,,1.50,0.90,1.20,2");
  gga(1, 1, 8);
  check("systems from GSA",
        s_state.status.constellations == GPS_CONSTELLATION_GLONASS);
}

static bool no_data(void) {
  gps_status_t status;
  gps_state_get_status(&s_state, s_now, &status);
  return status.no_data;
}

static void test_receiver_data(void) {
  const int64_t s = 1000000;
  start();
  s_now = 5 * s;
  check("startup grace period", !no_data());
  s_now++;
  check("nothing received", no_data());
  gps_state_feed(&s_state, "$GPGGA,120002.000,,,,,0,0,,,M,,M,,*00", s_now);
  check("bad checksum ignored", no_data());
  gga(1, 0, 0);
  check("searching without RMC", !no_data());
  check_state("searching", false, false, -1, 0);
  s_now += 5 * s;
  check("short pause", !no_data());
  s_now++;
  check("receiver stopped", no_data());
  gga(7, 1, 8);
  rmc(7, 1);
  check("data with a lock", !no_data());
  check_state("lock after silence", true, false, 1, 0);
  s_now += 6 * s;
  check("silent with a held fix", no_data());
  feed("GPGSV,1,1,01,01,40,083,42");
  check("GSV alone counts as data", !no_data());
  check_state("GSV alone cannot restore lock", false, false, 1, 6 * s);
}

static void test_first_sendable_position(void) {
  const int64_t s = 1000000;
  // The old RMC was still waiting for its GGA when the receiver fell silent.
  start();
  rmc(1, 1);
  s_now += 301 * s;
  check("pending RMC still reports a lock", rmc(2, 2));
  check_state("old pending position", true, true, 1, 301 * s);
  check("pending position expired", !gps_fix_usable(&s_state.fix, s_now, 300));
  check("new position after silence reported", gga(2, 1, 8));
  check_state("new position after silence", true, false, 2, 0);
  s_now += s;
  check("steady RMC waits for GGA", !rmc(3, 3));
  check("no repeat notification", !gga(3, 1, 8));

  // The held position stays usable even at the shortest Max GPS Age.
  start();
  gga(1, 1, 8);
  rmc(1, 1);
  s_now += 6 * s;
  for (int age = 6; age < 10; ++age) {
    gga(age + 1, 1, 3);
    check("lock reported only on return from gap",
          rmc(age + 1, 2) == (age == 6));
    check_state("held after a gap", true, true, 1, age * s);
    check("held position usable at minimum age limit",
          gps_fix_usable(&s_state.fix, s_now, MAX_GPS_AGE_MIN_S));
    s_now += s;
  }
  gga(11, 1, 3);
  check("position after hold reported", rmc(11, 3));
  check_state("after hold", true, true, 3, 0);
  s_now += s;
  gga(12, 1, 3);
  check("no repeat notification for weak fixes", !rmc(12, 4));
}

static void test_receiver_clock(void) {
  const int64_t s = 1000000;
  start();
  for (int i = 0; i <= 5; ++i) {
    gga(1, 1, 8);
    rmc(1, 1);
    s_now += s;
  }
  check_state("five seconds of repeated time", true, false, 1, s);
  gga(1, 1, 8);
  check("no new lock with frozen clock", !rmc(1, 1));
  check_state("frozen clock", false, false, 1, s);
  s_now += 300 * s;
  gga(1, 1, 8);
  rmc(1, 1);
  gps_status_t status;
  gps_state_get_status(&s_state, s_now, &status);
  check("frozen receiver still reports satellites", status.satellites == 8);
  check("frozen position expires", !gps_fix_usable(&s_state.fix, s_now, 300));
  s_now += s;
  gga(2, 1, 8);
  check("lock reported when clock resumes", rmc(2, 2));
  check_state("clock runs again", true, false, 2, 0);

  // Without GGA the previous RMC is accepted as weak on the next RMC.
  start();
  for (int i = 0; i < 7; ++i) {
    rmc(1, 1);
    s_now += s;
  }
  check_state("frozen clock, RMC only", false, true, 1, 2 * s);
  check("no stale RMC waiting for GGA", !gga(1, 1, 8));

  start();
  for (int i = 0; i < 100; ++i) {
    s_now += s / 10;
    gga(1 + i / 10, 1, 8);
    rmc(1 + i / 10, 1);
  }
  check_state("ten updates per second", true, false, 1, 0);

  start();
  feed("GPGGA,235959,4800.0000,N,01131.0000,E,1,8,0.9");
  feed("GPRMC,235959,A,4801.0000,N,01131.0000,E,0.1,0.0,050327,,,A");
  s_now += 6 * s;
  feed("GPGGA,000000,4800.0000,N,01131.0000,E,1,8,0.9");
  feed("GPRMC,000000,A,4802.0000,N,01131.0000,E,0.1,0.0,060327,,,A");
  check_state("midnight advances the clock", true, false, 2, 0);
}

int main(void) {
  test_state();
  test_receiver_data();
  test_first_sendable_position();
  test_receiver_clock();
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
  // The same correction also applies to a receiver only one year behind.
  check_date(2025, 12, 24, 2045, 8, 9);
  check_date_invalid(2027, 2, 29);
  check_date_invalid(2027, 13, 1);
  check_date_invalid(2027, 0, 1);
  check_date_invalid(2027, 4, 31);
  check_date_invalid(2046, 1, 1);
  check_date_invalid(2099, 12, 31);
  // Two rollovers back is not a rollover but a wrong date.
  check_date_invalid(2000, 1, 1);
  check_date_invalid(2006, 1, 1);

  check_build_time("Dec 21 2026", "09:08:07", true, 2026, 12, 21);
  // __DATE__ pads the day with a space.
  check_build_time("Jan  1 2027", "23:59:59", true, 2027, 1, 1);
  check_build_time("??? ?? ????", "??:??:??", false, 0, 0, 0);
  check_build_time("Foo 21 2026", "09:08:07", false, 0, 0, 0);
  check_build_time("Dec 21 2026", "24:00:00", false, 0, 0, 0);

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

  // Match the two sentences before normalizing a fresh fix for the camera.
  start();
  feed("GPGGA,235960.000,4800.0000,N,01131.0000,E,1,8,0.9,500,M,47,M,,");
  check("leap second lock",
        feed("GPRMC,235960.000,A,4800.0000,N,01131.0000,E,0.1,0.0,311228,,,A"));
  gps_fix_t leap_second = s_state.fix;
  check_advance(leap_second, 0, 2029, 1, 1, 0, 0, 0);
  check_advance(leap_second, 1, 2029, 1, 1, 0, 0, 1);
  leap_second.month = 6;
  leap_second.day = 30;
  check_advance(leap_second, 0, 2028, 7, 1, 0, 0, 0);
  leap_second.hour = 12;
  leap_second.minute = 34;
  check_advance(leap_second, 0, 2028, 6, 30, 12, 35, 0);

  gps_fix_t no_time = fix;
  no_time.time_valid = false;
  check_advance(no_time, 30, 2027, 12, 31, 23, 59, 30);

  check_unix_time(2000, 1, 1, 0, 0, 0, 946684800);
  check_unix_time(2026, 12, 23, 4, 26, 40, 1798000000);
  check_unix_time(2028, 2, 29, 23, 59, 59, 1835481599);
  check_unix_time(2028, 3, 1, 0, 0, 0, 1835481600);
  check_unix_time(2045, 12, 31, 23, 59, 59, 2398377599);
  check_unix_time(2026, 12, 23, 4, 26, 40, 0); // Not valid.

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
