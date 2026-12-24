#include "gps_parse.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "nmea_gsa.h"

// GPS counts weeks modulo 1024. Older receivers can report a date 1024 weeks in
// the past. Such a date is moved forward once, which is right until August 2045.
// A wrong date before 2026 can look like a rollover and land far in the future.
// Dates outside the corrected range prevent a lock. Move both limits forward
// together before the rollover window ends.
#define GPS_ROLLOVER_DAYS (1024 * 7)
#define FIRST_PLAUSIBLE_YEAR 2026
#define LAST_PLAUSIBLE_YEAR 2045
// [d]ddmm.mmmm with any number of decimals that NMEA receivers send.
#define DEG_MIN_MAX_LEN 16
// A fix is weak above this HDOP or with fewer than 4 satellites (2D only).
#define WEAK_FIX_HDOP 5.0
#define GOOD_FIX_MIN_SATELLITES 4
// A weak fix replaces a good position only after this time. Keep it short: when
// moving, an old position is soon worse than a weak fix.
#define GOOD_FIX_HOLD_US 10000000LL
// Allow two seconds for the next fix to arrive after the hold ends.
_Static_assert(GOOD_FIX_HOLD_US + 2000000LL <= MAX_GPS_AGE_MIN_S * 1000000LL,
               "Max GPS Age must cover the good fix hold and the next fix");
// Time out the lock on missing RMC and the data link on missing sentences.
#define GPS_DATA_TIMEOUT_US 5000000LL
// A fix this recent fits every Max GPS Age setting (MAX_GPS_AGE_MIN_S).
#define SENDABLE_MAX_AGE_S 5U
#define NO_SECOND (-1)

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

bool gps_parse_build_time(gps_fix_t *fix, const char *date, const char *time) {
  static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  char name[4];
  int day;
  int year;
  unsigned hour;
  unsigned minute;
  unsigned second;
  if (sscanf(date, "%3s %d %d", name, &day, &year) != 3 ||
      sscanf(time, "%2u:%2u:%2u", &hour, &minute, &second) != 3 || hour > 23 ||
      minute > 59 || second > 59) {
    return false;
  }
  const char *month = strstr(months, name);
  if (month == NULL ||
      !gps_parse_set_date(fix, year, (int)(month - months) / 3 + 1, day)) {
    return false;
  }
  fix->hour = (uint8_t)hour;
  fix->minute = (uint8_t)minute;
  fix->second = (uint8_t)second;
  fix->time_valid = true;
  return true;
}

void gps_fix_advance_time(gps_fix_t *fix, uint32_t seconds) {
  if (!fix || !fix->time_valid || (seconds == 0 && fix->second != 60) ||
      !date_valid(fix->year, fix->month, fix->day)) {
    return;
  }
  // Normalize a leap second even when the fix is less than a second old.
  uint32_t sod = (uint32_t)fix->hour * 3600u + (uint32_t)fix->minute * 60u +
                 fix->second + seconds;
  uint32_t days = sod / 86400u;
  sod %= 86400u;
  fix->hour = (uint8_t)(sod / 3600u);
  fix->minute = (uint8_t)((sod / 60u) % 60u);
  fix->second = (uint8_t)(sod % 60u);
  add_days(fix, days);
}

uint32_t gps_fix_unix_time(const gps_fix_t *fix) {
  if (!fix->time_valid || !date_valid(fix->year, fix->month, fix->day)) {
    return 0;
  }
  uint32_t days = 10957; // From 1970 to 2000, where date_valid() starts.
  for (int year = 2000; year < fix->year; ++year) {
    days += 337u + (uint32_t)days_in_month(year, 2);
  }
  for (int month = 1; month < fix->month; ++month) {
    days += (uint32_t)days_in_month(fix->year, month);
  }
  days += fix->day - 1u;
  return days * 86400u + fix->hour * 3600u + fix->minute * 60u + fix->second;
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

static int hex_value(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

static bool nmea_checksum_valid(const char *line) {
  if (!line || line[0] != '$') {
    return false;
  }
  const char *star = strchr(line, '*');
  if (!star || !star[1] || !star[2] || star[3] != '\0') {
    return false;
  }
  int high = hex_value(star[1]);
  int low = hex_value(star[2]);
  if (high < 0 || low < 0) {
    return false;
  }
  uint8_t checksum = 0;
  for (const char *p = line + 1; p < star; ++p) {
    checksum ^= (uint8_t)*p;
  }
  return checksum == (uint8_t)((high << 4) | low);
}

static bool parse_int_range(const char *value, int min, int max, int *out) {
  if (!value || value[0] == '\0') {
    return false;
  }
  char *end = NULL;
  long parsed = strtol(value, &end, 10);
  if (end == value || *end != '\0' || parsed < min || parsed > max) {
    return false;
  }
  *out = (int)parsed;
  return true;
}

static bool parse_time_hms(const char *value, uint8_t *hour, uint8_t *minute,
                           uint8_t *second) {
  if (!value || strlen(value) < 6) {
    return false;
  }
  for (int i = 0; i < 6; ++i) {
    if (!isdigit((unsigned char)value[i])) {
      return false;
    }
  }
  if (value[6] != '\0' && value[6] != '.') {
    return false;
  }
  int hh = (value[0] - '0') * 10 + (value[1] - '0');
  int mm = (value[2] - '0') * 10 + (value[3] - '0');
  int ss = (value[4] - '0') * 10 + (value[5] - '0');
  if (hh > 23 || mm > 59 || ss > 60) {
    return false;
  }
  *hour = (uint8_t)hh;
  *minute = (uint8_t)mm;
  *second = (uint8_t)ss;
  return true;
}

static int split_csv(char *buf, const char *fields[], int max_fields) {
  int count = 0;
  char *p = buf;
  while (count < max_fields) {
    fields[count++] = p;
    char *comma = strchr(p, ',');
    if (!comma) {
      break;
    }
    *comma = '\0';
    p = comma + 1;
  }
  return count;
}

// Copies the line into buf and splits it there. Returns the number of fields.
static int split_line(const char *line, char buf[GPS_LINE_MAX],
                      const char *fields[], int max_fields) {
  strncpy(buf, line, GPS_LINE_MAX - 1);
  buf[GPS_LINE_MAX - 1] = '\0';
  return split_csv(buf, fields, max_fields);
}

// Compares the sentence type and accepts any talker, such as GP, GL, GA or GN.
// Proprietary sentences start with P and are not standard types.
static bool is_sentence(const char *line, const char *type) {
  return line[0] == '$' && line[1] != 'P' && strncmp(line + 3, type, 3) == 0 &&
         line[6] == ',';
}

static int second_of_day(int hour, int minute, int second) {
  return hour * 3600 + minute * 60 + second;
}

// Receivers send RMC with or without a fix. The status of one that stopped
// sending would otherwise stay.
static bool rmc_timed_out(const gps_state_t *state, int64_t now_us) {
  return now_us - state->last_rmc_us > GPS_DATA_TIMEOUT_US;
}

// Without GSA, the talker of the GGA sentence is the only hint.
static gps_constellation_t talker_constellations(const char *line) {
  if (strncmp(line, "$GP", 3) == 0) {
    return GPS_CONSTELLATION_GPS;
  }
  if (strncmp(line, "$GL", 3) == 0) {
    return GPS_CONSTELLATION_GLONASS;
  }
  if (strncmp(line, "$GA", 3) == 0) {
    return GPS_CONSTELLATION_GALILEO;
  }
  if (strncmp(line, "$GN", 3) == 0) {
    // Several systems. Assume the most common pair.
    return GPS_CONSTELLATION_GPS | GPS_CONSTELLATION_GLONASS;
  }
  return GPS_CONSTELLATION_NONE;
}

// Stores the position of an RMC sentence. Returns true if there was no lock
// before.
static bool accept_position(gps_state_t *state, const gps_fix_t *fix,
                            bool weak) {
  bool locked = !state->status.has_lock;
  state->status.has_lock = true;
  state->status.weak_fix = weak;
  if (weak && state->last_good_fix_us != 0 &&
      fix->last_fix_time_us - state->last_good_fix_us < GOOD_FIX_HOLD_US) {
    // Keep the good position together with its own time, so its age is right.
    return locked;
  }
  if (!weak) {
    state->last_good_fix_us = fix->last_fix_time_us;
  }
  state->fix = *fix;
  return locked;
}

static bool accept_pending(gps_state_t *state, bool weak) {
  if (!state->rmc_pending) {
    return false;
  }
  state->rmc_pending = false;
  return accept_position(state, &state->rmc_fix, weak);
}

static bool feed_gga(gps_state_t *state, const char *line) {
  // GGA fields: 1=time, 6=fix quality, 7=satellites, 8=HDOP
  char buf[GPS_LINE_MAX];
  const char *fields[12] = {0};
  int quality = 0;
  int sats = 0;
  if (split_line(line, buf, fields, 12) < 9 ||
      !parse_int_range(fields[6], 0, 8, &quality) ||
      !parse_int_range(fields[7], 0, 64, &sats)) {
    return false;
  }
  char *end = NULL;
  double hdop = strtod(fields[8], &end);
  bool hdop_known = end != fields[8] && *end == '\0';

  uint8_t hour = 0;
  uint8_t minute = 0;
  uint8_t second = 0;
  state->gga_second = parse_time_hms(fields[1], &hour, &minute, &second)
                          ? second_of_day(hour, minute, second)
                          : NO_SECOND;
  // Quality 6 is estimated, see parse_rmc().
  state->gga_has_fix = quality > 0 && quality != 6;
  state->gga_weak = sats < GOOD_FIX_MIN_SATELLITES ||
                    (hdop_known && !(hdop <= WEAK_FIX_HDOP));
  state->status.satellites = (uint8_t)sats;
  if (state->gsa_supported) {
    // GGA comes once per position, so all GSA sentences of the last one are in.
    if (state->gsa_pending) {
      state->status.constellations = state->gsa_constellations;
      state->gsa_constellations = GPS_CONSTELLATION_NONE;
      state->gsa_pending = false;
    }
  } else {
    state->status.constellations = talker_constellations(line);
  }

  if (!state->gga_has_fix) {
    state->status.has_lock = false;
  }
  // Some receivers send RMC first. Its position waits for this GGA.
  if (state->rmc_pending && state->rmc_second == state->gga_second) {
    if (!state->gga_has_fix) {
      state->rmc_pending = false;
      return false;
    }
    return accept_pending(state, state->gga_weak);
  }
  return false;
}

static bool parse_rmc(const char *line, gps_fix_t *out) {
  // RMC fields: 1=time, 2=status, 3-6=position, 9=date, 12=mode
  char buf[GPS_LINE_MAX];
  const char *fields[20] = {0};
  int field_count = split_line(line, buf, fields, 20);
  if (field_count < 10 || fields[2][0] != 'A') {
    return false;
  }
  // Mode (NMEA 2.3 and later): E is extrapolated without satellites, N is no
  // fix. The last real position is kept instead.
  if (field_count > 12 && (fields[12][0] == 'E' || fields[12][0] == 'N')) {
    return false;
  }

  *out = (gps_fix_t){0};
  // RMC dates are exactly six digits (DDMMYY). A short year can otherwise
  // look plausible after rollover correction.
  int dd = 0;
  int mm = 0;
  int yy = 0;
  out->time_valid =
      parse_time_hms(fields[1], &out->hour, &out->minute, &out->second) &&
      strlen(fields[9]) == 6 && strspn(fields[9], "0123456789") == 6 &&
      sscanf(fields[9], "%2d%2d%2d", &dd, &mm, &yy) == 3 &&
      gps_parse_set_date(out, 2000 + yy, mm, dd);
  out->valid =
      gps_parse_deg_min(fields[3], fields[4], true, &out->lat_deg) &&
      gps_parse_deg_min(fields[5], fields[6], false, &out->lon_deg);
  return out->valid;
}

static bool feed_rmc(gps_state_t *state, const char *line, int64_t now_us) {
  if (rmc_timed_out(state, now_us)) {
    state->status.has_lock = false; // The first RMC after a gap.
  }
  state->last_rmc_us = now_us;
  // A position still waiting never got its GGA, so its quality is unknown.
  bool locked = accept_pending(state, true);

  gps_fix_t fix;
  if (!parse_rmc(line, &fix) || !fix.time_valid) {
    // The camera needs a date and time. Keep the last usable position and age.
    state->status.has_lock = false;
    return false;
  }
  fix.last_fix_time_us = now_us;
  int second = second_of_day(fix.hour, fix.minute, fix.second);
  // Repeated sentences from a frozen receiver must not refresh the position.
  // Several updates in the same second are normal on faster receivers.
  if (second != state->clock_second) {
    state->clock_second = second;
    state->clock_changed_us = now_us;
  } else if (now_us - state->clock_changed_us > GPS_DATA_TIMEOUT_US) {
    state->status.has_lock = false;
    return false;
  }
  if (second != state->gga_second) {
    state->rmc_fix = fix;
    state->rmc_second = second;
    state->rmc_pending = true;
    return locked;
  }
  if (!state->gga_has_fix) {
    state->status.has_lock = false;
    return false;
  }
  return accept_position(state, &fix, state->gga_weak) || locked;
}

void gps_state_init(gps_state_t *state) {
  *state = (gps_state_t){.gga_second = NO_SECOND, .clock_second = NO_SECOND};
}

bool gps_state_feed(gps_state_t *state, const char *line, int64_t now_us) {
  if (!nmea_checksum_valid(line)) {
    return false;
  }
  state->last_line_us = now_us;
  bool locked = false;
  if (is_sentence(line, "GGA")) {
    locked = feed_gga(state, line);
  } else if (is_sentence(line, "RMC")) {
    locked = feed_rmc(state, line, now_us);
  } else if (is_sentence(line, "GSA")) {
    state->gsa_constellations |= nmea_gsa_constellations(line);
    state->gsa_pending = true;
    state->gsa_supported = true;
  } else if (is_sentence(line, "GSV")) {
    nmea_gsv_feed(&state->gsv, line, now_us);
  }
  // A lock can arrive with an old pending RMC or a good fix held against
  // weaker ones. Notify again when the first fresh position is stored.
  bool sendable = state->status.has_lock && state->fix.time_valid &&
                  gps_fix_usable(&state->fix, now_us, SENDABLE_MAX_AGE_S);
  bool became_sendable = sendable && !state->sendable;
  state->sendable = sendable;
  return locked || became_sendable;
}

void gps_state_get_status(const gps_state_t *state, int64_t now_us,
                          gps_status_t *out) {
  if (rmc_timed_out(state, now_us)) {
    *out = (gps_status_t){0};
  } else {
    *out = state->status;
    nmea_gsv_get(&state->gsv, now_us, &out->visible, &out->strong);
  }
  out->no_data = now_us - state->last_line_us > GPS_DATA_TIMEOUT_US;
}
