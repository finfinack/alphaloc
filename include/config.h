#ifndef ALPHALOC_CONFIG_H
#define ALPHALOC_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "mac_prefix.h"

#define CONFIG_STR_MAX_32 32
#define CONFIG_STR_MAX_64 64
#define CONFIG_SSID_MAX_BYTES 32

#define GPS_INTERVAL_MIN_MS 1000U
#define GPS_INTERVAL_MAX_MS 60000U
// Keep a good fix usable while gps_parse.c holds it against weaker fixes.
#define MAX_GPS_AGE_MIN_S 15U
// A held position is sent as if current, so keep it to hours at most.
#define MAX_GPS_AGE_MAX_S 3600U
// A shorter window could close before anyone can connect, and without a window
// the setting could not be changed back.
#define CONFIG_WINDOW_MIN_S 60U
#define CONFIG_WINDOW_MAX_S 3600U
#define DISPLAY_OFF_MAX_S 3600U
#define TRACK_DAYS_MAX 90U
#define CAMERAS_MAX 2U // That can be connected at the same time.

typedef struct
{
  uint32_t gps_interval_ms;
  uint32_t max_gps_age_s;
  uint32_t config_window_s;
  uint32_t display_off_s; // After the last status change, 0 for never.
  bool track_log;         // Needs a hotspot password, see wifi_web.c.
  uint8_t scan_pct;       // Bluetooth scan duty cycle while looking for a camera.
  uint32_t track_days;    // Older points are deleted.
  uint8_t max_cameras;    // Connected at the same time, 1 to CAMERAS_MAX.
  // Comma-separated, see prefix_list.h.
  char camera_name_prefix[CONFIG_STR_MAX_64];
  char camera_mac_prefix[MAC_PREFIX_LIST_LEN];
  char tz_rule[CONFIG_STR_MAX_64]; // See timezone.h; empty uses the offsets.
  int16_t tz_offset_min;
  int16_t dst_offset_min;
  char wifi_ssid[CONFIG_SSID_MAX_BYTES + 1];
  char wifi_pass[CONFIG_STR_MAX_64];
  char ap_ssid[CONFIG_SSID_MAX_BYTES + 1];
  char ap_pass[CONFIG_STR_MAX_64];
} app_config_t;

void config_set_defaults(app_config_t *cfg);
void config_validate(app_config_t *cfg);
bool config_load(app_config_t *cfg);
bool config_save(const app_config_t *cfg);
bool config_apply(app_config_t *cfg, const app_config_t *new_cfg);
// True while the hotspot uses the password generated for this device.
bool config_ap_pass_is_generated(const app_config_t *cfg);
bool config_get_snapshot(const app_config_t *cfg, app_config_t *out);

#endif
