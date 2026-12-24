#ifndef ALPHALOC_GPS_PARSE_H
#define ALPHALOC_GPS_PARSE_H

// NMEA parsing and position state for gps.c, and the gps.h helpers
// gps_fix_advance_time() and gps_fix_usable(). No ESP-IDF calls, so that it can
// be tested on the development machine, see test/host/test_gps_parse.c.

#include <stdbool.h>

#include "gps.h"
#include "nmea_gsv.h"

#define GPS_LINE_MAX 128

typedef struct {
  gps_fix_t fix;       // Last accepted position, kept without a lock.
  gps_status_t status; // Use gps_state_get_status().
  int64_t last_rmc_us;
  int64_t last_line_us; // Any sentence with a valid checksum.
  int64_t last_good_fix_us;
  // Time of day in the last dated RMC and when it last changed.
  int clock_second;
  int64_t clock_changed_us;
  bool sendable; // The last sentence left a lock with a fresh position.
  // RMC has the position and GGA its quality. They belong together if they have
  // the same time. Receivers differ in which one they send first.
  gps_fix_t rmc_fix;
  int rmc_second; // Second of the day, like gga_second.
  bool rmc_pending;
  int gga_second;
  bool gga_has_fix;
  bool gga_weak;
  // Systems from the GSA sentences since the last GGA.
  gps_constellation_t gsa_constellations;
  bool gsa_pending;
  bool gsa_supported;
  nmea_gsv_t gsv;
} gps_state_t;

void gps_state_init(gps_state_t *state);
// Takes one line without its line ending. Reports a new lock or the first
// fresh position after a lock with a held or expired position.
bool gps_state_feed(gps_state_t *state, const char *line, int64_t now_us);
void gps_state_get_status(const gps_state_t *state, int64_t now_us,
                          gps_status_t *out);

bool gps_parse_deg_min(const char *value, const char *hemisphere,
                       bool is_latitude, double *out);
// Leaves the fix unchanged and returns false if the date is not plausible.
bool gps_parse_set_date(gps_fix_t *fix, int year, int month, int day);
// Sets the date and time from __DATE__ and __TIME__. Returns false, with
// time_valid unchanged, if they are not plausible.
bool gps_parse_build_time(gps_fix_t *fix, const char *date, const char *time);
// Seconds since 1970 of the fix's date and time, or 0 if they are not known.
uint32_t gps_fix_unix_time(const gps_fix_t *fix);

#endif
