#ifndef ALPHALOC_NMEA_GSV_H
#define ALPHALOC_NMEA_GSV_H

#include <stdint.h>

#define NMEA_GSV_SYSTEMS 5

typedef struct {
  // From the last complete group of sentences.
  uint8_t visible;
  uint8_t strong;
  int64_t updated_us;
  // The group being received.
  uint8_t next_message; // 0 while waiting for the first one.
  uint8_t strong_so_far;
} nmea_gsv_system_t;

typedef struct {
  nmea_gsv_system_t systems[NMEA_GSV_SYSTEMS];
} nmea_gsv_t; // Start with all zeros.

// Takes one GSV sentence with a valid checksum. Receivers send a group of them
// for each satellite system.
void nmea_gsv_feed(nmea_gsv_t *gsv, const char *line, int64_t now_us);
// Satellites that the receiver expects in the sky, and how many of them it
// receives well enough for a first fix.
void nmea_gsv_get(const nmea_gsv_t *gsv, int64_t now_us, uint8_t *visible,
                  uint8_t *strong);

#endif
