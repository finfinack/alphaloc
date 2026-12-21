#include "gps_parse.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

// GPS counts weeks modulo 1024. Older receivers can report a date 1024 weeks in
// the past. Such a date is moved forward once, which is right until August 2045.
#define GPS_ROLLOVER_DAYS (1024 * 7)
#define FIRST_PLAUSIBLE_YEAR 2026
#define LAST_PLAUSIBLE_YEAR 2045
// [d]ddmm.mmmm with any number of decimals that NMEA receivers send.
#define DEG_MIN_MAX_LEN 16

// month must be 1..12.
static int days_in_month(int year, int month) {
  static const uint8_t days[] = {31, 28, 31, 30, 31, 30,
                                 31, 31, 30, 31, 30, 31};
  bool leap = ((year % 4) == 0 && ((year % 100) != 0 || (year % 400) == 0));
  if (month == 2 && leap) {
    return 29;
  }
  return days[month - 1];
}

static bool date_valid(int year, int month, int day) {
  if (year < 2000 || year > 2099 || month < 1 || month > 12 || day < 1) {
    return false;
  }
  return day <= days_in_month(year, month);
}

static void add_days(gps_fix_t *fix, uint32_t days) {
  for (; days > 0; --days) {
    if (fix->day < days_in_month(fix->year, fix->month)) {
      fix->day++;
    } else if (fix->month < 12) {
      fix->day = 1;
      fix->month++;
    } else {
      fix->day = 1;
      fix->month = 1;
      fix->year++;
    }
  }
}

bool gps_parse_set_date(gps_fix_t *fix, int year, int month, int day) {
  if (!date_valid(year, month, day)) {
    return false;
  }
  gps_fix_t date = {
      .year = (uint16_t)year, .month = (uint8_t)month, .day = (uint8_t)day};
  if (date.year < FIRST_PLAUSIBLE_YEAR) {
    add_days(&date, GPS_ROLLOVER_DAYS);
  }
  // A date still out of range after one rollover is not a rollover.
  if (date.year < FIRST_PLAUSIBLE_YEAR || date.year > LAST_PLAUSIBLE_YEAR) {
    return false;
  }
  fix->year = date.year;
  fix->month = date.month;
  fix->day = date.day;
  return true;
}

void gps_fix_advance_time(gps_fix_t *fix, uint32_t seconds) {
  if (!fix || !fix->time_valid || seconds == 0 ||
      !date_valid(fix->year, fix->month, fix->day)) {
    return;
  }
  // Normalizes a leap second (ss == 60) into the next minute.
  uint32_t sod = (uint32_t)fix->hour * 3600u + (uint32_t)fix->minute * 60u +
                 fix->second + seconds;
  uint32_t days = sod / 86400u;
  sod %= 86400u;
  fix->hour = (uint8_t)(sod / 3600u);
  fix->minute = (uint8_t)((sod / 60u) % 60u);
  fix->second = (uint8_t)(sod % 60u);
  add_days(fix, days);
}

bool gps_fix_usable(const gps_fix_t *fix, int64_t now_us, uint32_t max_age_s) {
  if (!fix || !fix->valid) {
    return false;
  }
  int64_t age_us = now_us - fix->last_fix_time_us;
  return age_us >= 0 && age_us <= (int64_t)max_age_s * 1000000LL;
}

// Digits with at most one decimal point and a digit before it. strtod() alone
// would also accept signs, exponents, hex, "inf" and "nan".
static bool is_plain_decimal(const char *value) {
  bool point = false;
  size_t len = 0;
  for (const char *p = value; *p != '\0'; ++p, ++len) {
    if (*p == '.' && !point && p != value) {
      point = true;
    } else if (!isdigit((unsigned char)*p)) {
      return false;
    }
  }
  return len > 0 && len <= DEG_MIN_MAX_LEN;
}

bool gps_parse_deg_min(const char *value, const char *hemisphere,
                       bool is_latitude, double *out) {
  if (value == NULL || !is_plain_decimal(value)) {
    return false;
  }
  double v = strtod(value, NULL);
  double deg = floor(v / 100.0);
  double min = v - (deg * 100.0);
  if (min < 0.0 || min >= 60.0) {
    return false;
  }
  double max_deg = is_latitude ? 90.0 : 180.0;
  if (deg > max_deg) {
    return false;
  }
  double parsed = deg + (min / 60.0);
  if (parsed > max_deg) {
    return false;
  }
  if (hemisphere == NULL || hemisphere[0] == '\0' || hemisphere[1] != '\0') {
    return false;
  }
  if (is_latitude) {
    if (hemisphere[0] == 'S') {
      parsed = -parsed;
    } else if (hemisphere[0] != 'N') {
      return false;
    }
  } else {
    if (hemisphere[0] == 'W') {
      parsed = -parsed;
    } else if (hemisphere[0] != 'E') {
      return false;
    }
  }
  *out = parsed;
  return true;
}
