#include "config.h"

#include <string.h>

#include "ble_scan.h"
#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "timezone.h"

#define NVS_NAMESPACE "alphaloc"
#define TZ_OFFSET_MIN_MIN -1440
#define TZ_OFFSET_MAX_MIN 1440
#define DEFAULT_TZ_RULE "CET-1CEST,M3.5.0,M10.5.0/3"

static const char *TAG = "config";
// Writers hold the save mutex through the flash commit and RAM update.
// Readers take only the config mutex, held just long enough for a copy.
static SemaphoreHandle_t s_save_mutex = NULL;
static SemaphoreHandle_t s_config_mutex = NULL;

#ifndef ALPHALOC_DEFAULT_WIFI_SSID
// Network of earlier versions. Anyone could set up a network with these
// credentials and change the settings, so it is no longer joined.
#define OLD_DEFAULT_WIFI_SSID "WiFi"
#define OLD_DEFAULT_WIFI_PASS "changeme"
#endif

#ifndef ALPHALOC_DEFAULT_AP_PASS
// Default of earlier versions. It is public, so it is no longer accepted.
#define OLD_DEFAULT_AP_PASS "alphaloc1234"
#define GENERATED_AP_PASS_LEN 12
// Default hotspot password of this device, set once by config_load().
static char s_generated_ap_pass[GENERATED_AP_PASS_LEN + 1];
#endif

// config_load() runs before the tasks start. Reserve storage for both locks
// so a low heap cannot leave settings shared without a lock.
static void config_ensure_mutexes(void)
{
  static StaticSemaphore_t config_storage;
  static StaticSemaphore_t save_storage;
  if (s_config_mutex == NULL)
  {
    s_config_mutex = xSemaphoreCreateMutexStatic(&config_storage);
  }
  if (s_save_mutex == NULL)
  {
    s_save_mutex = xSemaphoreCreateMutexStatic(&save_storage);
  }
}

static void config_set_str_default(char *dst, size_t dst_len, const char *src)
{
  if (!dst || dst_len == 0)
  {
    return;
  }
  if (!src)
  {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dst_len - 1);
  dst[dst_len - 1] = '\0';
}

static void config_terminate_str(char *dst, size_t dst_len)
{
  if (dst && dst_len > 0)
  {
    dst[dst_len - 1] = '\0';
  }
}

static void config_reset_default_str(char *dst, size_t dst_len,
                                     const char *src)
{
  config_set_str_default(dst, dst_len, src);
}

void config_set_defaults(app_config_t *cfg)
{
  memset(cfg, 0, sizeof(*cfg));
  cfg->gps_interval_ms = 5000;
  cfg->max_gps_age_s = 300;
  cfg->config_window_s = 300;
  cfg->display_off_s = 30;
  cfg->scan_pct = BLE_SCAN_DEFAULT_PCT;
  cfg->max_cameras = 1;
  cfg->track_log = false;
  cfg->track_days = 7;
  config_set_str_default(cfg->tz_rule, sizeof(cfg->tz_rule), DEFAULT_TZ_RULE);
  cfg->tz_offset_min = 60;
  cfg->dst_offset_min = 0;
#ifdef ALPHALOC_DEFAULT_CAMERA_NAME_PREFIX
  config_set_str_default(cfg->camera_name_prefix,
                         sizeof(cfg->camera_name_prefix),
                         ALPHALOC_DEFAULT_CAMERA_NAME_PREFIX);
#else
  cfg->camera_name_prefix[0] = '\0';
#endif

#ifdef ALPHALOC_DEFAULT_CAMERA_MAC_PREFIX
  config_set_str_default(cfg->camera_mac_prefix,
                         sizeof(cfg->camera_mac_prefix),
                         ALPHALOC_DEFAULT_CAMERA_MAC_PREFIX);
#else
  cfg->camera_mac_prefix[0] = '\0';
#endif

#ifdef ALPHALOC_DEFAULT_AP_SSID
  config_set_str_default(cfg->ap_ssid, sizeof(cfg->ap_ssid),
                         ALPHALOC_DEFAULT_AP_SSID);
#else
  config_set_str_default(cfg->ap_ssid, sizeof(cfg->ap_ssid), "AlphaLoc");
#endif

#ifdef ALPHALOC_DEFAULT_AP_PASS
  config_set_str_default(cfg->ap_pass, sizeof(cfg->ap_pass),
                         ALPHALOC_DEFAULT_AP_PASS);
#else
  config_set_str_default(cfg->ap_pass, sizeof(cfg->ap_pass),
                         s_generated_ap_pass);
#endif

#ifdef ALPHALOC_DEFAULT_WIFI_SSID
  config_set_str_default(cfg->wifi_ssid, sizeof(cfg->wifi_ssid),
                         ALPHALOC_DEFAULT_WIFI_SSID);
#else
  // No network: the hotspot starts right away.
  cfg->wifi_ssid[0] = '\0';
#endif

#ifdef ALPHALOC_DEFAULT_WIFI_PASS
  config_set_str_default(cfg->wifi_pass, sizeof(cfg->wifi_pass),
                         ALPHALOC_DEFAULT_WIFI_PASS);
#else
  cfg->wifi_pass[0] = '\0';
#endif
}

void config_validate(app_config_t *cfg)
{
  if (!cfg)
  {
    return;
  }

  app_config_t defaults;
  config_set_defaults(&defaults);

  if (cfg->gps_interval_ms < GPS_INTERVAL_MIN_MS ||
      cfg->gps_interval_ms > GPS_INTERVAL_MAX_MS)
  {
    cfg->gps_interval_ms = defaults.gps_interval_ms;
  }
  if (cfg->max_gps_age_s < MAX_GPS_AGE_MIN_S)
  {
    cfg->max_gps_age_s = MAX_GPS_AGE_MIN_S;
  }
  else if (cfg->max_gps_age_s > MAX_GPS_AGE_MAX_S)
  {
    cfg->max_gps_age_s = MAX_GPS_AGE_MAX_S;
  }
  if (cfg->config_window_s < CONFIG_WINDOW_MIN_S)
  {
    cfg->config_window_s = CONFIG_WINDOW_MIN_S;
  }
  else if (cfg->config_window_s > CONFIG_WINDOW_MAX_S)
  {
    cfg->config_window_s = defaults.config_window_s;
  }
  if (cfg->display_off_s > DISPLAY_OFF_MAX_S)
  {
    cfg->display_off_s = defaults.display_off_s;
  }
  if (!ble_scan_mode(cfg->scan_pct))
  {
    cfg->scan_pct = defaults.scan_pct;
  }
  if (cfg->max_cameras < 1 || cfg->max_cameras > CAMERAS_MAX)
  {
    cfg->max_cameras = defaults.max_cameras;
  }
  if (cfg->track_days < 1 || cfg->track_days > TRACK_DAYS_MAX)
  {
    cfg->track_days = defaults.track_days;
  }
  if (cfg->tz_offset_min < TZ_OFFSET_MIN_MIN ||
      cfg->tz_offset_min > TZ_OFFSET_MAX_MIN)
  {
    cfg->tz_offset_min = defaults.tz_offset_min;
  }
  if (cfg->dst_offset_min < TZ_OFFSET_MIN_MIN ||
      cfg->dst_offset_min > TZ_OFFSET_MAX_MIN)
  {
    cfg->dst_offset_min = defaults.dst_offset_min;
  }

  config_terminate_str(cfg->tz_rule, sizeof(cfg->tz_rule));
  if (cfg->tz_rule[0] != '\0' && !timezone_rule_valid(cfg->tz_rule))
  {
    ESP_LOGW(TAG, "Ignoring invalid time zone rule");
    cfg->tz_rule[0] = '\0';
  }
  config_terminate_str(cfg->camera_name_prefix,
                       sizeof(cfg->camera_name_prefix));
  config_terminate_str(cfg->camera_mac_prefix, sizeof(cfg->camera_mac_prefix));
  if (!mac_prefix_list_normalize(cfg->camera_mac_prefix))
  {
    // Kept, because without the filter any camera could connect.
    ESP_LOGW(TAG, "Camera MAC prefix is not valid and matches no camera");
  }
  config_terminate_str(cfg->wifi_ssid, sizeof(cfg->wifi_ssid));
  config_terminate_str(cfg->wifi_pass, sizeof(cfg->wifi_pass));
  config_terminate_str(cfg->ap_ssid, sizeof(cfg->ap_ssid));
  config_terminate_str(cfg->ap_pass, sizeof(cfg->ap_pass));

  if (cfg->ap_ssid[0] == '\0')
  {
    config_reset_default_str(cfg->ap_ssid, sizeof(cfg->ap_ssid),
                             defaults.ap_ssid);
  }
  size_t ap_pass_len = strlen(cfg->ap_pass);
  if (ap_pass_len > 0 && ap_pass_len < 8)
  {
    config_reset_default_str(cfg->ap_pass, sizeof(cfg->ap_pass),
                             defaults.ap_pass);
  }
  if (cfg->ap_pass[0] == '\0')
  {
    cfg->track_log = false; // Nothing would protect it.
  }
}

static void config_read_str(nvs_handle_t nvs, const char *key, char *out,
                            size_t out_len)
{
  size_t len = out_len;
  esp_err_t err = nvs_get_str(nvs, key, out, &len);
  if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND)
  {
    ESP_LOGW(TAG, "Ignoring invalid NVS string %s: %s", key,
             esp_err_to_name(err));
  }
}

#ifndef ALPHALOC_DEFAULT_AP_PASS
// Must run before Bluetooth and WiFi start, see bootloader_random_enable().
static void load_generated_ap_pass(void)
{
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
  bool opened = err == ESP_OK;
  if (opened)
  {
    config_read_str(nvs, "ap_gen", s_generated_ap_pass,
                    sizeof(s_generated_ap_pass));
    s_generated_ap_pass[GENERATED_AP_PASS_LEN] = '\0';
  }
  if (strlen(s_generated_ap_pass) != GENERATED_AP_PASS_LEN)
  {
    // 32 characters that are hard to confuse, so every byte maps evenly.
    static const char k_chars[] = "abcdefghijkmnpqrstuvwxyz23456789";
    uint8_t random[GENERATED_AP_PASS_LEN];
    bootloader_random_enable();
    esp_fill_random(random, sizeof(random));
    bootloader_random_disable();
    for (size_t i = 0; i < sizeof(random); ++i)
    {
      s_generated_ap_pass[i] = k_chars[random[i] % 32];
    }
    s_generated_ap_pass[GENERATED_AP_PASS_LEN] = '\0';
    if (opened)
    {
      err = nvs_set_str(nvs, "ap_gen", s_generated_ap_pass);
      if (err == ESP_OK)
        err = nvs_commit(nvs);
    }
    if (err != ESP_OK)
    {
      ESP_LOGW(TAG, "Hotspot password not saved, it will change on restart: %s",
               esp_err_to_name(err));
    }
  }
  if (opened)
  {
    nvs_close(nvs);
  }
}
#endif

bool config_load(app_config_t *cfg)
{
#ifndef ALPHALOC_DEFAULT_AP_PASS
  load_generated_ap_pass();
#endif
  config_set_defaults(cfg);
  config_ensure_mutexes();

  nvs_handle_t nvs;
  esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
  if (err != ESP_OK)
  {
    ESP_LOGW(TAG, "NVS open failed, using defaults: %s", esp_err_to_name(err));
    config_validate(cfg);
    return false;
  }

  nvs_get_u32(nvs, "gps_int_ms", &cfg->gps_interval_ms);
  nvs_get_u32(nvs, "max_age_s", &cfg->max_gps_age_s);
  nvs_get_u32(nvs, "cfg_win_s", &cfg->config_window_s);
  nvs_get_u32(nvs, "disp_off_s", &cfg->display_off_s);
  nvs_get_u8(nvs, "scan_pct", &cfg->scan_pct);
  nvs_get_u8(nvs, "cam_max", &cfg->max_cameras);
  uint8_t track_log = 0;
  nvs_get_u8(nvs, "track_log", &track_log);
  cfg->track_log = track_log != 0;
  nvs_get_u32(nvs, "track_days", &cfg->track_days);
  bool offsets_saved = false;
  int16_t tz = cfg->tz_offset_min;
  int16_t dst = cfg->dst_offset_min;
  uint16_t old_tz = 0;
  uint16_t old_dst = 0;
  if (nvs_get_i16(nvs, "tz_off", &tz) == ESP_OK)
  {
    cfg->tz_offset_min = tz;
    offsets_saved = true;
  }
  else if (nvs_get_u16(nvs, "tz_off", &old_tz) == ESP_OK)
  {
    cfg->tz_offset_min = (int16_t)old_tz;
    offsets_saved = true;
  }
  if (nvs_get_i16(nvs, "dst_off", &dst) == ESP_OK)
  {
    cfg->dst_offset_min = dst;
  }
  else if (nvs_get_u16(nvs, "dst_off", &old_dst) == ESP_OK)
  {
    cfg->dst_offset_min = (int16_t)old_dst;
  }
  // Settings saved before time zone rules existed have offsets only. Keep them,
  // except for the old default, which is Central European summer time.
  if (offsets_saved && (cfg->tz_offset_min != 60 || cfg->dst_offset_min != 60))
  {
    cfg->tz_rule[0] = '\0';
  }
  config_read_str(nvs, "tz_rule", cfg->tz_rule, sizeof(cfg->tz_rule));

  config_read_str(nvs, "cam_name", cfg->camera_name_prefix,
                  sizeof(cfg->camera_name_prefix));
  config_read_str(nvs, "cam_mac", cfg->camera_mac_prefix,
                  sizeof(cfg->camera_mac_prefix));
  config_read_str(nvs, "wifi_ssid", cfg->wifi_ssid, sizeof(cfg->wifi_ssid));
  config_read_str(nvs, "wifi_pass", cfg->wifi_pass, sizeof(cfg->wifi_pass));
  config_read_str(nvs, "ap_ssid", cfg->ap_ssid, sizeof(cfg->ap_ssid));
  config_read_str(nvs, "ap_pass", cfg->ap_pass, sizeof(cfg->ap_pass));
#ifndef ALPHALOC_DEFAULT_WIFI_SSID
  if (strcmp(cfg->wifi_ssid, OLD_DEFAULT_WIFI_SSID) == 0 &&
      strcmp(cfg->wifi_pass, OLD_DEFAULT_WIFI_PASS) == 0)
  {
    cfg->wifi_ssid[0] = '\0';
    cfg->wifi_pass[0] = '\0';
  }
#endif
#ifndef ALPHALOC_DEFAULT_AP_PASS
  if (strcmp(cfg->ap_pass, OLD_DEFAULT_AP_PASS) == 0)
  {
    config_set_str_default(cfg->ap_pass, sizeof(cfg->ap_pass),
                           s_generated_ap_pass);
  }
#endif

  nvs_close(nvs);
  config_validate(cfg);
  return true;
}

static bool config_save_unlocked(const app_config_t *cfg)
{
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "NVS open failed: %s", esp_err_to_name(err));
    return false;
  }

  err = nvs_set_u32(nvs, "gps_int_ms", cfg->gps_interval_ms);
  if (err == ESP_OK)
    err = nvs_set_u32(nvs, "max_age_s", cfg->max_gps_age_s);
  if (err == ESP_OK)
    err = nvs_set_u32(nvs, "cfg_win_s", cfg->config_window_s);
  if (err == ESP_OK)
    err = nvs_set_u32(nvs, "disp_off_s", cfg->display_off_s);
  if (err == ESP_OK)
    err = nvs_set_u8(nvs, "scan_pct", cfg->scan_pct);
  if (err == ESP_OK)
    err = nvs_set_u8(nvs, "cam_max", cfg->max_cameras);
  if (err == ESP_OK)
    err = nvs_set_u8(nvs, "track_log", cfg->track_log);
  if (err == ESP_OK)
    err = nvs_set_u32(nvs, "track_days", cfg->track_days);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "tz_rule", cfg->tz_rule);
  if (err == ESP_OK)
    err = nvs_set_i16(nvs, "tz_off", cfg->tz_offset_min);
  if (err == ESP_OK)
    err = nvs_set_i16(nvs, "dst_off", cfg->dst_offset_min);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "cam_name", cfg->camera_name_prefix);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "cam_mac", cfg->camera_mac_prefix);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "wifi_ssid", cfg->wifi_ssid);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "wifi_pass", cfg->wifi_pass);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "ap_ssid", cfg->ap_ssid);
  if (err == ESP_OK)
    err = nvs_set_str(nvs, "ap_pass", cfg->ap_pass);
  if (err == ESP_OK)
  {
    err = nvs_commit(nvs);
  }
  nvs_close(nvs);

  if (err != ESP_OK)
  {
    ESP_LOGE(TAG, "NVS save failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

static bool save_settings(const app_config_t *next, app_config_t *active)
{
  config_ensure_mutexes();
  if (!s_save_mutex || !s_config_mutex ||
      xSemaphoreTake(s_save_mutex, pdMS_TO_TICKS(1000)) != pdTRUE)
  {
    ESP_LOGW(TAG, "Failed to acquire config save mutex");
    return false;
  }
  app_config_t validated = *next;
  config_validate(&validated);
  bool ok = config_save_unlocked(&validated);
  if (ok && active)
  {
    // Flash is committed. Wait for any snapshot in progress before publishing.
    if (xSemaphoreTake(s_config_mutex, portMAX_DELAY) != pdTRUE)
    {
      ESP_LOGE(TAG, "Settings saved but could not update active config");
      xSemaphoreGive(s_save_mutex);
      return false;
    }
    *active = validated;
    xSemaphoreGive(s_config_mutex);
  }
  xSemaphoreGive(s_save_mutex);
  return ok;
}

bool config_save(const app_config_t *cfg)
{
  return cfg && save_settings(cfg, NULL);
}

bool config_apply(app_config_t *cfg, const app_config_t *new_cfg)
{
  return cfg && new_cfg && save_settings(new_cfg, cfg);
}

bool config_ap_pass_is_generated(const app_config_t *cfg)
{
#ifdef ALPHALOC_DEFAULT_AP_PASS
  (void)cfg;
  return false;
#else
  return strcmp(cfg->ap_pass, s_generated_ap_pass) == 0;
#endif
}

bool config_get_snapshot(const app_config_t *cfg, app_config_t *out)
{
  if (!cfg || !out)
  {
    return false;
  }

  config_ensure_mutexes();
  if (!s_config_mutex ||
      xSemaphoreTake(s_config_mutex, pdMS_TO_TICKS(100)) != pdTRUE)
  {
    return false;
  }
  *out = *cfg;
  xSemaphoreGive(s_config_mutex);
  return true;
}
