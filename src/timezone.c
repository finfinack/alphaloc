#include "timezone.h"

#include <stddef.h>

#define MINUTES_PER_DAY 1440

typedef struct {
  int month;
  int week; // 5 means the last one in the month.
  int weekday; // 0 is Sunday.
  int minute; // Local time of the change, relative to midnight.
} change_t;

typedef struct {
  int std_offset_min;
  int dst_offset_min; // On top of the standard offset; 0 without DST.
  change_t start;
  change_t end;
} rule_t;

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_alpha(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static bool skip_char(const char **p, char c) {
  if (**p != c) {
    return false;
  }
  (*p)++;
  return true;
}

// Reads up to three digits.
static bool read_number(const char **p, int min, int max, int *out) {
  int value = 0;
  int digits = 0;
  while (digits < 3 && is_digit(**p)) {
    value = value * 10 + (**p - '0');
    (*p)++;
    digits++;
  }
  if (digits == 0 || is_digit(**p) || value < min || value > max) {
    return false;
  }
  *out = value;
  return true;
}

// Skips a zone name: at least three letters, or letters, digits and signs
// between angle brackets.
static bool skip_name(const char **p) {
  int len = 0;
  if (skip_char(p, '<')) {
    while (is_alpha(**p) || is_digit(**p) || **p == '+' || **p == '-') {
      (*p)++;
      len++;
    }
    return len >= 3 && skip_char(p, '>');
  }
  while (is_alpha(**p)) {
    (*p)++;
    len++;
  }
  return len >= 3;
}

// Reads [+-]hours[:minutes] as minutes.
static bool read_time(const char **p, int max_hours, int *out) {
  bool negative = skip_char(p, '-');
  if (!negative) {
    skip_char(p, '+');
  }
  int hours = 0;
  int minutes = 0;
  if (!read_number(p, 0, max_hours, &hours) ||
      (skip_char(p, ':') && !read_number(p, 0, 59, &minutes))) {
    return false;
  }
  int total = hours * 60 + minutes;
  *out = negative ? -total : total;
  return true;
}

static bool read_change(const char **p, change_t *out) {
  out->minute = 2 * 60;
  return skip_char(p, ',') && skip_char(p, 'M') &&
         read_number(p, 1, 12, &out->month) && skip_char(p, '.') &&
         read_number(p, 1, 5, &out->week) && skip_char(p, '.') &&
         read_number(p, 0, 6, &out->weekday) &&
         (!skip_char(p, '/') || read_time(p, 167, &out->minute));
}

static bool parse_rule(const char *p, rule_t *out) {
  if (p == NULL) {
    return false;
  }
  *out = (rule_t){0};
  int west_min = 0;
  // POSIX offsets count westwards, so UTC+1 is written as -1.
  if (!skip_name(&p) || !read_time(&p, 24, &west_min)) {
    return false;
  }
  out->std_offset_min = -west_min;
  if (*p == '\0') {
    return true;
  }
  if (!skip_name(&p)) {
    return false;
  }
  out->dst_offset_min = 60;
  if (*p != ',') {
    if (!read_time(&p, 24, &west_min)) {
      return false;
    }
    out->dst_offset_min = -west_min - out->std_offset_min;
  }
  return read_change(&p, &out->start) && read_change(&p, &out->end) &&
         *p == '\0';
}

static bool is_leap_year(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int days_in_month(int year, int month) {
  static const uint8_t days[] = {31, 28, 31, 30, 31, 30,
                                 31, 31, 30, 31, 30, 31};
  return month == 2 && is_leap_year(year) ? 29 : days[month - 1];
}

// Days since 2000-01-01, which was a Saturday.
static int32_t day_number(int year, int month, int day) {
  int32_t days = day - 1;
  for (int y = 2000; y < year; ++y) {
    days += is_leap_year(y) ? 366 : 365;
  }
  for (int m = 1; m < month; ++m) {
    days += days_in_month(year, m);
  }
  return days;
}

// Local time of the change in minutes since 2000-01-01.
static int32_t change_time(const change_t *change, int year) {
  int32_t first = day_number(year, change->month, 1);
  int first_weekday = (int)((first + 6) % 7);
  int day = 1 + (change->weekday - first_weekday + 7) % 7 +
            (change->week - 1) * 7;
  if (day > days_in_month(year, change->month)) {
    day -= 7;
  }
  return (first + day - 1) * MINUTES_PER_DAY + change->minute;
}

bool timezone_rule_valid(const char *rule) {
  rule_t parsed;
  return parse_rule(rule, &parsed);
}

bool timezone_get_offsets(const char *rule, int year, int month, int day,
                          int hour, int minute, int16_t *std_offset_min,
                          int16_t *dst_offset_min) {
  rule_t parsed;
  if (!parse_rule(rule, &parsed) || year < 2000 || year > 2099 || month < 1 ||
      month > 12 || day < 1 || day > days_in_month(year, month) || hour < 0 ||
      hour > 23 || minute < 0 || minute > 59) {
    return false;
  }
  *std_offset_min = (int16_t)parsed.std_offset_min;
  *dst_offset_min = 0;
  if (parsed.dst_offset_min == 0) {
    return true;
  }
  int32_t now = day_number(year, month, day) * MINUTES_PER_DAY + hour * 60 +
                minute + parsed.std_offset_min;
  // Near New Year the local year can differ from the UTC year.
  if (now < day_number(year, 1, 1) * MINUTES_PER_DAY) {
    year--;
  } else if (now >= day_number(year + 1, 1, 1) * MINUTES_PER_DAY) {
    year++;
  }
  // Compare in standard time. The end is given in daylight saving time.
  int32_t start = change_time(&parsed.start, year);
  int32_t end = change_time(&parsed.end, year) - parsed.dst_offset_min;
  // In the southern hemisphere daylight saving spans New Year.
  bool dst = start < end ? (now >= start && now < end)
                         : (now >= start || now < end);
  if (dst) {
    *dst_offset_min = (int16_t)parsed.dst_offset_min;
  }
  return true;
}
