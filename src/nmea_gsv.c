#include "nmea_gsv.h"

#include <stdlib.h>
#include <string.h>

// GSV fields: 1=sentences in the group, 2=number of this one, 3=satellites in
// view, then up to four satellites with 4 fields each. The last is the signal.
#define FIRST_SIGNAL_FIELD 7
#define LAST_SIGNAL_FIELD 19
#define FIELDS_PER_SATELLITE 4

// Signal in dB-Hz. Below about this, a satellite's orbit data, which the first
// fix needs, is hard to receive.
#define STRONG_SIGNAL 30
// Some receivers send GSV only every 5 seconds.
#define GROUP_TIMEOUT_US 15000000LL
#define MAX_VISIBLE 64

static nmea_gsv_system_t *find_system(nmea_gsv_t *gsv, const char *line) {
  static const char talkers[NMEA_GSV_SYSTEMS][3] = {"GP", "GL", "GA", "GB",
                                                    "GQ"};
  // Older sentences name BeiDou BD.
  const char *talker = strncmp(line + 1, "BD", 2) == 0 ? "GB" : line + 1;
  for (int i = 0; i < NMEA_GSV_SYSTEMS; ++i) {
    if (strncmp(talker, talkers[i], 2) == 0) {
      return &gsv->systems[i];
    }
  }
  return NULL;
}

void nmea_gsv_feed(nmea_gsv_t *gsv, const char *line, int64_t now_us) {
  nmea_gsv_system_t *system = find_system(gsv, line);
  if (system == NULL) {
    return;
  }
  long total = 0;
  long message = 0;
  long visible = -1;
  uint8_t strong = 0;
  const char *p = line;
  for (int field = 1; (p = strchr(p, ',')) != NULL; ++field) {
    ++p;
    long value = strtol(p, NULL, 10); // 0 if the field is empty.
    if (field == 1) {
      total = value;
    } else if (field == 2) {
      message = value;
    } else if (field == 3) {
      visible = value;
    } else if (field >= FIRST_SIGNAL_FIELD && field <= LAST_SIGNAL_FIELD &&
               field % FIELDS_PER_SATELLITE ==
                   FIRST_SIGNAL_FIELD % FIELDS_PER_SATELLITE &&
               value >= STRONG_SIGNAL) {
      strong++;
    }
  }

  if (message == 1) {
    system->next_message = 1;
    system->strong_so_far = 0;
  }
  if (visible < 0 || visible > MAX_VISIBLE || message < 1 || message > total ||
      total > 9 || message != system->next_message) {
    system->next_message = 0; // A sentence was lost. Wait for the next group.
    return;
  }
  system->strong_so_far += strong;
  system->next_message++;
  if (message == total) {
    system->visible = (uint8_t)visible;
    system->strong = system->strong_so_far;
    system->updated_us = now_us;
    system->next_message = 0;
  }
}

void nmea_gsv_get(const nmea_gsv_t *gsv, int64_t now_us, uint8_t *visible,
                  uint8_t *strong) {
  *visible = 0;
  *strong = 0;
  for (int i = 0; i < NMEA_GSV_SYSTEMS; ++i) {
    const nmea_gsv_system_t *system = &gsv->systems[i];
    if (now_us - system->updated_us <= GROUP_TIMEOUT_US) {
      *visible += system->visible;
      *strong += system->strong;
    }
  }
}
