#ifndef ALPHALOC_NMEA_GSA_H
#define ALPHALOC_NMEA_GSA_H

#include "gps.h"

// Satellite systems used for the position, from one GSA sentence with a valid
// checksum. Receivers can send several GSA sentences per position, one for each
// system, so combine the results.
gps_constellation_t nmea_gsa_constellations(const char *line);

#endif
