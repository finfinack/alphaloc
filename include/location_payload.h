#ifndef ALPHALOC_LOCATION_PAYLOAD_H
#define ALPHALOC_LOCATION_PAYLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gps.h"

#define LOCATION_PAYLOAD_MAX 95

// Builds the message that Sony cameras expect in DD11. The offsets are only
// sent with send_tz_dst. Returns false without a position, time and date.
bool location_payload_build(const gps_fix_t *fix, bool send_tz_dst,
                            int16_t tz_off_min, int16_t dst_off_min,
                            uint8_t out[LOCATION_PAYLOAD_MAX], size_t *out_len);

#endif
