// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/nmea_gsa.c test/host/test_nmea_gsa.c -o /tmp/gsa_test
//   /tmp/gsa_test

#include <stdio.h>

#include "nmea_gsa.h"

#define GPS GPS_CONSTELLATION_GPS
#define GLONASS GPS_CONSTELLATION_GLONASS
#define GALILEO GPS_CONSTELLATION_GALILEO
#define BEIDOU GPS_CONSTELLATION_BEIDOU

static int s_failures;

// The caller checks checksums, so these are placeholders.
static void check(const char *line, unsigned want) {
  unsigned got = nmea_gsa_constellations(line);
  if (got != want) {
    printf("FAIL %s: got %u, want %u\n", line, got, want);
    s_failures++;
  }
}

int main(void) {
  // NMEA 4.10 and later, such as the MAX-M10S: the system ID decides. Galileo
  // and BeiDou satellites reuse the numbers of GPS satellites.
  check("$GNGSA,A,3,10,12,23,,,,,,,,,,1.50,0.90,1.20,1*00", GPS);
  check("$GNGSA,A,3,70,71,,,,,,,,,,,1.50,0.90,1.20,2*00", GLONASS);
  check("$GNGSA,A,3,04,09,,,,,,,,,,,1.50,0.90,1.20,3*00", GALILEO);
  check("$GNGSA,A,3,19,20,,,,,,,,,,,1.50,0.90,1.20,4*00", BEIDOU);
  check("$GNGSA,A,3,02,,,,,,,,,,,,1.50,0.90,1.20,5*00", 0);
  // No satellites in use.
  check("$GNGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99,1*00", 0);

  // Older versions have no system ID.
  check("$GNGSA,A,3,10,12,,,,,,,,,,,1.50,0.90,1.20*00", GPS);
  check("$GNGSA,A,3,70,71,,,,,,,,,,,1.50,0.90,1.20*00", GLONASS);
  check("$GNGSA,A,3,10,70,,,,,,,,,,,1.50,0.90,1.20*00", GPS | GLONASS);
  check("$GPGSA,A,3,10,33,,,,,,,,,,,1.50,0.90,1.20*00", GPS);
  check("$GLGSA,A,3,70,,,,,,,,,,,,1.50,0.90,1.20*00", GLONASS);
  check("$GAGSA,A,3,04,,,,,,,,,,,,1.50,0.90,1.20*00", GALILEO);
  check("$GBGSA,A,3,19,,,,,,,,,,,,1.50,0.90,1.20*00", BEIDOU);
  check("$BDGSA,A,3,19,,,,,,,,,,,,1.50,0.90,1.20*00", BEIDOU);

  // Incomplete sentences.
  check("$GNGSA,A,3*00", 0);
  check("$GNGSA,A,3,10,12,,,,,,,,,,,1.50,0.90,1.20,*00", GPS);
  check("$GNGSA", 0);

  if (s_failures > 0) {
    printf("%d failed\n", s_failures);
    return 1;
  }
  printf("ok\n");
  return 0;
}
