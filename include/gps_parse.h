#ifndef ALPHALOC_GPS_PARSE_H
#define ALPHALOC_GPS_PARSE_H

// NMEA field parsing and date arithmetic for gps.c, and the gps.h helpers
// gps_fix_advance_time() and gps_fix_usable(). No ESP-IDF calls, so that
// it can be tested on the development machine, see test/host/test_gps_parse.c.

#include <stdbool.h>

#include "gps.h"

// Converts an NMEA [d]ddmm.mmmm value and its N/S or E/W hemisphere to signed
// degrees. Returns false for anything else.
bool gps_parse_deg_min(const char *value, const char *hemisphere,
                       bool is_latitude, double *out);

// Sets the date of the fix, moving a date from before the GPS week rollover
// forward by 1024 weeks. Leaves the fix unchanged and returns false if the
// date is not plausible.
bool gps_parse_set_date(gps_fix_t *fix, int year, int month, int day);

#endif
