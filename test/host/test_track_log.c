// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/track_log.c test/host/test_track_log.c -lm \
//     -o /tmp/track_test
//   /tmp/track_test

#include <stdio.h>
#include <string.h>

#include "track_log.h"

#define SECTORS 4
#define PER_SECTOR 255
#define T0 1800000000u

static int s_failures;
static uint8_t s_mem[SECTORS * TRACK_SECTOR_SIZE];
static int s_erases;
static int s_writes_left = -1; // Power fails after these, if not negative.
static bool s_read_fails;
static bool s_fail_next_read;
static bool s_fail_next_erase;

static bool mem_read(uint32_t offset, void *data, size_t len) {
  if (s_fail_next_read) {
    s_fail_next_read = false;
    return false;
  }
  if (s_read_fails || offset + len > sizeof(s_mem)) {
    return false;
  }
  memcpy(data, &s_mem[offset], len);
  return true;
}

static bool mem_write(uint32_t offset, const void *data, size_t len) {
  if (offset + len > sizeof(s_mem)) {
    return false;
  }
  if (s_writes_left == 0) {
    len /= 2; // The power fails in the middle.
  }
  for (size_t i = 0; i < len; ++i) {
    s_mem[offset + i] &= ((const uint8_t *)data)[i];
  }
  if (s_writes_left == 0) {
    return false;
  }
  if (s_writes_left > 0) {
    s_writes_left--;
  }
  return true;
}

static bool mem_erase(uint32_t offset, size_t len) {
  if (s_fail_next_erase) {
    s_fail_next_erase = false;
    return false;
  }
  if (offset % TRACK_SECTOR_SIZE != 0 || len != TRACK_SECTOR_SIZE ||
      offset + len > sizeof(s_mem)) {
    return false;
  }
  memset(&s_mem[offset], 0xFF, len);
  s_erases++;
  return true;
}

static const track_flash_t k_flash = {.size = sizeof(s_mem),
                                      .read = mem_read,
                                      .write = mem_write,
                                      .erase = mem_erase};
static track_log_t s_log;

static void expect(const char *name, bool ok) {
  if (!ok) {
    printf("FAIL %s\n", name);
    s_failures++;
  }
}

static track_point_t make_point(uint32_t time) {
  return (track_point_t){.time = time,
                         .lat_e7 = (int32_t)(time - T0) - 100,
                         .lon_e7 = 100 - (int32_t)(time - T0),
                         .satellites = 7};
}

static void append(uint32_t first, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    if (!track_log_append(&s_log, make_point(T0 + first + i))) {
      expect("append", false);
      return;
    }
  }
}

// The log has to hold exactly the points from first, one per second.
static void check(const char *name, uint32_t first, uint32_t count) {
  for (int reopened = 0; reopened < 2; ++reopened) {
    track_cursor_t cursor = {0};
    track_point_t points[16];
    uint32_t total = 0;
    int n;
    while ((n = track_log_read(&s_log, &cursor, points, 16)) > 0) {
      for (int i = 0; i < n; ++i, ++total) {
        track_point_t want = make_point(T0 + first + total);
        if (points[i].time != want.time || points[i].lat_e7 != want.lat_e7 ||
            points[i].lon_e7 != want.lon_e7 || points[i].satellites != 7) {
          printf("FAIL %s: point %u has time %u\n", name, (unsigned)total,
                 (unsigned)(points[i].time - T0));
          s_failures++;
          return;
        }
      }
    }
    if (n != 0 || total != count) {
      printf("FAIL %s%s: %u points, want %u\n", name,
             reopened ? " after a restart" : "", (unsigned)total,
             (unsigned)count);
      s_failures++;
    }
    expect("open", track_log_open(&s_log, &k_flash));
  }
}

static void reset(uint8_t content) {
  memset(s_mem, content, sizeof(s_mem));
  expect("open", track_log_open(&s_log, &k_flash));
}

static void test_log(void) {
  reset(0xFF);
  check("empty", 0, 0);
  expect("expire empty", track_log_expire(&s_log, T0, T0));
  append(0, 1);
  check("one point", 0, 1);
  append(1, PER_SECTOR - 1);
  check("one sector", 0, PER_SECTOR);
  append(PER_SECTOR, 1);
  check("second sector", 0, PER_SECTOR + 1);
  append(PER_SECTOR + 1, 3 * PER_SECTOR - 1);
  check("full", 0, 4 * PER_SECTOR);
  s_erases = 0;
  append(4 * PER_SECTOR, 1);
  expect("one erase per sector", s_erases == 1);
  check("oldest sector replaced", PER_SECTOR, 3 * PER_SECTOR + 1);
  append(4 * PER_SECTOR + 1, 20 * PER_SECTOR);
  check("many rounds", 21 * PER_SECTOR, 3 * PER_SECTOR + 1);

  // Content that was never a log.
  reset(0x00);
  check("zeros", 0, 0);
  append(0, PER_SECTOR + 1);
  check("after zeros", 0, PER_SECTOR + 1);
  reset(0xA5);
  check("garbage", 0, 0);
  append(0, 1);
  check("after garbage", 0, 1);
}

static bool in_memory(uint32_t time) {
  for (size_t i = 0; i < sizeof(s_mem); i += 16) {
    if (memcmp(&s_mem[i], &time, sizeof(time)) == 0) {
      return true;
    }
  }
  return false;
}

static void test_expiry(void) {
  reset(0xFF);
  append(0, 3 * PER_SECTOR);
  s_erases = 0;
  expect("nothing to expire", track_log_expire(&s_log, T0, T0 + 10000));
  expect("no erase", s_erases == 0);
  check("nothing expired", 0, 3 * PER_SECTOR);

  expect("expire", track_log_expire(&s_log, T0 + 300, T0 + 10000));
  expect("gone from the flash", !in_memory(T0) && !in_memory(T0 + 299));
  expect("still there", in_memory(T0 + 300));
  expect("only whole sectors erased", s_erases == 1);
  check("expired", 300, 3 * PER_SECTOR - 300);
  append(3 * PER_SECTOR, 2 * PER_SECTOR);
  check("continues after expiry", 300, 5 * PER_SECTOR - 300);

  expect("expire all", track_log_expire(&s_log, T0 + 9000, T0 + 10000));
  check("all expired", 0, 0);
  append(9000, 2);
  check("continues after all expired", 9000, 2);

  expect("expire all of a started sector",
         track_log_expire(&s_log, T0 + 9002, T0 + 10000));
  append(9002, 2); // Without a restart in between.
  check("continues in the started sector", 9002, 2);

  // A wrong date in the future would otherwise stay for years.
  append(20000, 1);
  expect("expire", track_log_expire(&s_log, T0, T0 + 10000));
  check("future", 9002, 2);

  expect("clear", track_log_clear(&s_log));
  check("cleared", 0, 0);
  expect("cleared flash", !in_memory(T0 + 9002));
  append(5, 3);
  check("continues after clear", 5, 3);
}

static void test_clear(void) {
  reset(0xFF);
  s_erases = 0;
  expect("clear empty", track_log_clear(&s_log));
  expect("no erase of blank sectors", s_erases == 0);
  append(0, PER_SECTOR + 1);
  s_erases = 0;
  expect("clear two sectors", track_log_clear(&s_log));
  expect("one erase per used sector", s_erases == 2);
  check("cleared both sectors", 0, 0);

  // An erased header can hide positions, even in the last slot.
  append(0, PER_SECTOR);
  memset(s_mem, 0xFF, TRACK_SECTOR_SIZE - sizeof(track_point_t));
  expect("open with erased header", track_log_open(&s_log, &k_flash));
  check("invisible point", 0, 0);
  uint32_t last = T0 + PER_SECTOR - 1;
  expect("point still in flash", in_memory(last));
  s_erases = 0;
  expect("clear damaged sector", track_log_clear(&s_log));
  expect("hidden point erased", s_erases == 1 && !in_memory(last));

  append(0, 1);
  s_fail_next_read = true;
  expect("report failed blank check", !track_log_clear(&s_log));
  expect("unreadable sector erased", !in_memory(T0));

  append(0, PER_SECTOR + 1);
  s_fail_next_erase = true;
  expect("report failed erase", !track_log_clear(&s_log));
  expect("later sectors still cleared", !in_memory(T0 + PER_SECTOR));
  check("failed sector still readable", 0, PER_SECTOR);
  expect("retry clear", track_log_clear(&s_log));
  append(7, 2);
  check("continues after retry", 7, 2);
}

static void test_faults(void) {
  // The power fails while a point is written.
  reset(0xFF);
  append(0, 10);
  s_writes_left = 0;
  expect("failed write", !track_log_append(&s_log, make_point(T0 + 10)));
  s_writes_left = -1;
  check("torn point", 0, 10);
  append(10, PER_SECTOR);
  check("continues after a torn point", 0, 10 + PER_SECTOR);

  // The power fails while a sector is started.
  reset(0xFF);
  append(0, 4 * PER_SECTOR);
  s_writes_left = 0;
  expect("failed sector",
         !track_log_append(&s_log, make_point(T0 + 4 * PER_SECTOR)));
  s_writes_left = -1;
  check("torn sector", PER_SECTOR, 3 * PER_SECTOR);
  append(4 * PER_SECTOR, 1);
  check("continues after a torn sector", PER_SECTOR, 3 * PER_SECTOR + 1);

  track_cursor_t cursor = {0};
  track_point_t points[4];
  s_read_fails = true;
  expect("read failure", track_log_read(&s_log, &cursor, points, 4) == -1);
  expect("expiry failure", !track_log_expire(&s_log, 1, 2));
  expect("open failure", !track_log_open(&s_log, &k_flash));
  s_read_fails = false;
}

// The log goes on while a browser downloads it.
static void test_read_while_writing(void) {
  reset(0xFF);
  append(0, 4 * PER_SECTOR);
  track_cursor_t cursor = {0};
  track_point_t points[16];
  uint32_t last = 0;
  int n;
  int rounds = 0;
  while ((n = track_log_read(&s_log, &cursor, points, 16)) > 0) {
    for (int i = 0; i < n; ++i) {
      expect("in order", points[i].time > last);
      last = points[i].time;
    }
    if (rounds++ == 2) {
      append(4 * PER_SECTOR, PER_SECTOR + 1);
    }
  }
  expect("read to the end", n == 0 && last == T0 + 5 * PER_SECTOR);
}

static void test_due(void) {
  track_point_t none = {0};
  track_point_t last = {.time = T0, .lat_e7 = 470000000, .lon_e7 = 80000000};
  track_point_t point = last;
  expect("first point", track_point_due(&none, &last));
  point.time = T0 + 299;
  expect("not moved", !track_point_due(&last, &point));
  point.time = T0 + 300;
  expect("not moved for long", track_point_due(&last, &point));
  point.time = T0 + 10;
  point.lat_e7 += 1300; // 14.5 m
  expect("moved a little", !track_point_due(&last, &point));
  point.lat_e7 -= 2 * 1300 + 100;
  expect("moved south", track_point_due(&last, &point));
  // Degrees of longitude are shorter here: 0.68 of those at the equator.
  point = last;
  point.lon_e7 += 1900;
  expect("moved east a little", !track_point_due(&last, &point));
  point.lon_e7 += 200;
  expect("moved east", track_point_due(&last, &point));
  point = last;
  point.time = T0 - 1;
  expect("clock set back", track_point_due(&last, &point));
}

static void test_clock(void) {
  track_clock_t clock = {0};
  expect("no time", track_clock_now(&clock, 100) == 0);
  track_clock_update(&clock, T0, 100);
  track_clock_update(&clock, T0 + 20, 120);
  expect("too early", track_clock_now(&clock, 120) == 0);
  track_clock_update(&clock, T0 + 31, 130);
  expect("steady", track_clock_now(&clock, 140) == T0 + 41);
  expect("without GPS", track_clock_now(&clock, 4000) == T0 + 3901);
  // The date jumps. No points may expire because of it.
  track_clock_update(&clock, T0 + 86400 * 100, 4010);
  expect("jump", track_clock_now(&clock, 4010) == 0);
  track_clock_update(&clock, T0 + 3921, 4020);
  expect("jump back", track_clock_now(&clock, 4020) == 0);
  track_clock_update(&clock, T0 + 3951, 4050);
  expect("steady again", track_clock_now(&clock, 4050) == T0 + 3951);
}

static void test_log_clock(void) {
  const uint32_t day = 86400;
  const uint32_t five_years = 5 * 365 * day;
  reset(0xFF);
  expect("no clock", !track_log_clock_plausible(&s_log, 0, 0));
  expect("empty log", track_log_clock_plausible(&s_log, T0, 0));
  expect("build time zone", track_log_clock_plausible(&s_log, T0, T0 + day));
  expect("before build", !track_log_clock_plausible(&s_log, T0, T0 + day + 1));

  append(0, 300);
  const uint32_t newest = T0 + 299;
  expect("normal retention",
         track_log_clock_plausible(&s_log, newest + 9 * day, T0));
  expect("five years unused",
         track_log_clock_plausible(&s_log, newest + five_years, T0));
  expect("longer than five years",
         !track_log_clock_plausible(&s_log, newest + five_years + 1, T0));
  expect("wrong rollover",
         !track_log_clock_plausible(&s_log, newest + 1024 * 7 * day, T0));
  expect("future points can expire",
         track_log_clock_plausible(&s_log, T0 - 2 * day, 0));
  s_read_fails = true;
  expect("unreadable log", !track_log_clock_plausible(&s_log, newest, T0));
  s_read_fails = false;
  check("clock checks preserve points", 0, 300);
  expect("read recovered", track_log_clock_plausible(&s_log, newest, T0));
}

static void check_gpx(track_point_t point, uint32_t previous,
                      const char *want) {
  char got[TRACK_GPX_POINT_MAX];
  size_t len = track_gpx_point(got, &point, previous);
  if (len != strlen(want) || strcmp(got, want) != 0) {
    printf("FAIL GPX: got %swant %s", got, want);
    s_failures++;
  }
}

static void test_gpx(void) {
  track_point_t point = {.time = 1798000000,
                         .lat_e7 = 473769001,
                         .lon_e7 = -5,
                         .satellites = 9};
  check_gpx(point, 0,
            "<trkpt lat=\"47.3769001\" lon=\"-0.0000005\">"
            "<time>2026-12-23T04:26:40Z</time><sat>9</sat></trkpt>\n");
  point.lat_e7 = -900000000;
  point.lon_e7 = -1800000000;
  point.satellites = 255;
  check_gpx(point, point.time - 901,
            "</trkseg><trkseg>\n"
            "<trkpt lat=\"-90.0000000\" lon=\"-180.0000000\">"
            "<time>2026-12-23T04:26:40Z</time><sat>255</sat></trkpt>\n");
  point.lat_e7 = 0;
  point.lon_e7 = 1800000000;
  check_gpx(point, point.time - 900,
            "<trkpt lat=\"0.0000000\" lon=\"180.0000000\">"
            "<time>2026-12-23T04:26:40Z</time><sat>255</sat></trkpt>\n");
}

int main(void) {
  test_log();
  test_expiry();
  test_clear();
  test_faults();
  test_read_while_writing();
  test_due();
  test_clock();
  test_log_clock();
  test_gpx();
  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
