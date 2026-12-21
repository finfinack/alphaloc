#ifndef ALPHALOC_TRACK_H
#define ALPHALOC_TRACK_H

// Records positions in flash while the setting is on, and deletes them after the
// time that the settings allow, also while it is off.

#include <stdbool.h>

#include "config.h"
#include "track_log.h"

void track_init(const app_config_t *cfg);
bool track_available(void);
bool track_has_points(void);
// See track_log_read().
int track_read(track_cursor_t *cursor, track_point_t *out, int max);
// Can take several seconds.
bool track_clear(void);

#endif
