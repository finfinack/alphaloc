#include "location_payload.h"

#include <math.h>
#include <string.h>

bool location_payload_build(const gps_fix_t *fix, bool send_tz_dst,
                            int16_t tz_off_min, int16_t dst_off_min,
                            uint8_t out[LOCATION_PAYLOAD_MAX], size_t *out_len) {
  // Cameras may set their clock from this, so never send a made-up time.
  if (!fix || !fix->valid || !fix->time_valid || fix->year == 0) {
    return false;
  }

  const size_t total_len = send_tz_dst ? LOCATION_PAYLOAD_MAX : 91;

  int32_t lat_scaled = (int32_t)llround(fix->lat_deg * 1e7);
  int32_t lon_scaled = (int32_t)llround(fix->lon_deg * 1e7);

  out[0] = (uint8_t)((send_tz_dst ? 0x5D : 0x59) >> 8);
  out[1] = (uint8_t)((send_tz_dst ? 0x5D : 0x59) & 0xFF);

  out[2] = 0x08;
  out[3] = 0x02;
  out[4] = 0xFC;
  out[5] = send_tz_dst ? 0x03 : 0x00;
  out[6] = 0x00;
  out[7] = 0x00;
  out[8] = 0x10;
  out[9] = 0x10;
  out[10] = 0x10;

  out[11] = (uint8_t)((uint32_t)lat_scaled >> 24);
  out[12] = (uint8_t)((uint32_t)lat_scaled >> 16);
  out[13] = (uint8_t)((uint32_t)lat_scaled >> 8);
  out[14] = (uint8_t)((uint32_t)lat_scaled);
  out[15] = (uint8_t)((uint32_t)lon_scaled >> 24);
  out[16] = (uint8_t)((uint32_t)lon_scaled >> 16);
  out[17] = (uint8_t)((uint32_t)lon_scaled >> 8);
  out[18] = (uint8_t)((uint32_t)lon_scaled);

  out[19] = (uint8_t)(fix->year >> 8);
  out[20] = (uint8_t)(fix->year & 0xFF);
  out[21] = fix->month;
  out[22] = fix->day;
  out[23] = fix->hour;
  out[24] = fix->minute;
  out[25] = fix->second;

  memset(out + 26, 0, total_len - 26);

  if (send_tz_dst) {
    uint16_t tz = (uint16_t)tz_off_min;
    uint16_t dst = (uint16_t)dst_off_min;
    out[91] = (uint8_t)(tz >> 8);
    out[92] = (uint8_t)(tz & 0xFF);
    out[93] = (uint8_t)(dst >> 8);
    out[94] = (uint8_t)(dst & 0xFF);
  }

  *out_len = total_len;
  return true;
}
