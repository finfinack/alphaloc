#include "nmea_gsa.h"

#include <stdlib.h>
#include <string.h>

// GSA fields: 3-14=satellite numbers, 18=system ID (NMEA 4.10 and later)
#define FIRST_SATELLITE_FIELD 3
#define LAST_SATELLITE_FIELD 14
#define SYSTEM_ID_FIELD 18

static gps_constellation_t from_system_id(char id) {
  switch (id) {
    case '1':
      return GPS_CONSTELLATION_GPS;
    case '2':
      return GPS_CONSTELLATION_GLONASS;
    case '3':
      return GPS_CONSTELLATION_GALILEO;
    case '4':
      return GPS_CONSTELLATION_BEIDOU;
    default:
      return GPS_CONSTELLATION_NONE; // Regional systems, such as QZSS.
  }
}

// Other numbers are correction satellites or depend on the receiver.
static gps_constellation_t from_satellite_number(long number) {
  if (number >= 1 && number <= 32) {
    return GPS_CONSTELLATION_GPS;
  }
  if (number >= 65 && number <= 96) {
    return GPS_CONSTELLATION_GLONASS;
  }
  return GPS_CONSTELLATION_NONE;
}

gps_constellation_t nmea_gsa_constellations(const char *line) {
  bool has_satellites = false;
  unsigned by_number = 0;
  char system_id = '\0';

  const char *p = line;
  for (int field = 1; (p = strchr(p, ',')) != NULL; ++field) {
    ++p;
    if (field >= FIRST_SATELLITE_FIELD && field <= LAST_SATELLITE_FIELD) {
      long number = strtol(p, NULL, 10); // 0 if the field is empty.
      if (number > 0) {
        has_satellites = true;
        by_number |= from_satellite_number(number);
      }
    } else if (field == SYSTEM_ID_FIELD && *p != '*') {
      system_id = *p;
    }
  }

  if (!has_satellites) {
    return GPS_CONSTELLATION_NONE;
  }
  if (system_id != '\0') {
    return from_system_id(system_id);
  }
  if (strncmp(line, "$GL", 3) == 0) {
    return GPS_CONSTELLATION_GLONASS;
  }
  if (strncmp(line, "$GA", 3) == 0) {
    return GPS_CONSTELLATION_GALILEO;
  }
  if (strncmp(line, "$GB", 3) == 0 || strncmp(line, "$BD", 3) == 0) {
    return GPS_CONSTELLATION_BEIDOU;
  }
  return (gps_constellation_t)by_number;
}
