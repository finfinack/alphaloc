#ifndef ALPHALOC_TIMEZONE_H
#define ALPHALOC_TIMEZONE_H

#include <stdbool.h>
#include <stdint.h>

// Time zone rules use the POSIX TZ format, for example
// "CET-1CEST,M3.5.0,M10.5.0/3". Daylight saving dates are only supported in the
// "Mmonth.week.day" form, and times and offsets only down to minutes.
bool timezone_rule_valid(const char *rule);

// Gets the offsets in minutes to add to UTC at the given UTC date and time: the
// zone's standard offset, and the daylight saving offset on top of it (0 while
// it does not apply). Returns false if the rule or the date is invalid.
bool timezone_get_offsets(const char *rule, int year, int month, int day,
                          int hour, int minute, int16_t *std_offset_min,
                          int16_t *dst_offset_min);

#endif
