// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude -Itest/host/stubs src/config.c src/timezone.c \
//     src/mac_prefix.c test/host/test_config.c -o /tmp/config_test
//   /tmp/config_test

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ble_scan.h"
#include "config.h"
#include "freertos/semphr.h"
#include "nvs.h"

static int s_failures;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("FAIL line %d: %s\n", __LINE__, #cond);                           \
      s_failures++;                                                            \
    }                                                                          \
  } while (0)

// --- Flash storage, kept in memory. ---

typedef enum { T_U8, T_U16, T_I16, T_U32, T_STR } nvs_type_t;
#define APP 1
typedef struct {
  nvs_handle_t space;
  char key[16];
  nvs_type_t type;
  uint32_t number;
  char text[128];
} nvs_entry_t;

static nvs_entry_t s_nvs[32];
static size_t s_nvs_count;
static bool s_nvs_missing;         // nvs_open() fails.
static const char *s_nvs_fail_key; // Writing this key fails.
static void (*s_on_write)(void);

static nvs_entry_t *nvs_find(nvs_handle_t space, const char *key) {
  for (size_t i = 0; i < s_nvs_count; ++i) {
    if (s_nvs[i].space == space && strcmp(s_nvs[i].key, key) == 0) {
      return &s_nvs[i];
    }
  }
  return NULL;
}

static esp_err_t nvs_put(nvs_handle_t space, const char *key, nvs_type_t type,
                         uint32_t number, const char *text) {
  if (s_on_write) {
    void (*callback)(void) = s_on_write;
    s_on_write = NULL;
    callback();
  }
  if (s_nvs_fail_key && strcmp(key, s_nvs_fail_key) == 0) {
    return ESP_FAIL;
  }
  nvs_entry_t *entry = nvs_find(space, key);
  if (!entry) {
    if (s_nvs_count == sizeof(s_nvs) / sizeof(s_nvs[0]) ||
        strlen(key) >= sizeof(entry->key)) {
      return ESP_FAIL;
    }
    entry = &s_nvs[s_nvs_count++];
    entry->space = space;
    strcpy(entry->key, key);
  }
  entry->type = type;
  entry->number = number;
  entry->text[0] = '\0';
  if (text) {
    if (strlen(text) >= sizeof(entry->text)) {
      return ESP_FAIL;
    }
    strcpy(entry->text, text);
  }
  return ESP_OK;
}

static esp_err_t nvs_get(nvs_handle_t space, const char *key, nvs_type_t type,
                         uint32_t *number) {
  const nvs_entry_t *entry = nvs_find(space, key);
  if (!entry) {
    return ESP_ERR_NVS_NOT_FOUND;
  }
  if (entry->type != type) {
    return ESP_ERR_NVS_TYPE_MISMATCH;
  }
  *number = entry->number;
  return ESP_OK;
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out) {
  (void)mode;
  if (s_nvs_missing) {
    return ESP_FAIL;
  }
  if (strcmp(name, "alphaloc") == 0) {
    *out = APP;
  } else {
    return ESP_FAIL;
  }
  return ESP_OK;
}
void nvs_close(nvs_handle_t nvs) { (void)nvs; }
esp_err_t nvs_commit(nvs_handle_t nvs) {
  (void)nvs;
  return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t nvs, const char *key, uint8_t *out) {
  uint32_t number;
  esp_err_t err = nvs_get(nvs, key, T_U8, &number);
  if (err == ESP_OK) {
    *out = (uint8_t)number;
  }
  return err;
}
esp_err_t nvs_get_u16(nvs_handle_t nvs, const char *key, uint16_t *out) {
  uint32_t number;
  esp_err_t err = nvs_get(nvs, key, T_U16, &number);
  if (err == ESP_OK) {
    *out = (uint16_t)number;
  }
  return err;
}
esp_err_t nvs_get_i16(nvs_handle_t nvs, const char *key, int16_t *out) {
  uint32_t number;
  esp_err_t err = nvs_get(nvs, key, T_I16, &number);
  if (err == ESP_OK) {
    *out = (int16_t)(uint16_t)number;
  }
  return err;
}
esp_err_t nvs_get_u32(nvs_handle_t nvs, const char *key, uint32_t *out) {
  return nvs_get(nvs, key, T_U32, out);
}
esp_err_t nvs_get_str(nvs_handle_t nvs, const char *key, char *out,
                      size_t *len) {
  const nvs_entry_t *entry = nvs_find(nvs, key);
  if (!entry) {
    return ESP_ERR_NVS_NOT_FOUND;
  }
  if (entry->type != T_STR) {
    return ESP_ERR_NVS_TYPE_MISMATCH;
  }
  size_t needed = strlen(entry->text) + 1;
  if (*len < needed) {
    *len = needed;
    return ESP_ERR_NVS_INVALID_LENGTH;
  }
  memcpy(out, entry->text, needed);
  *len = needed;
  return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t nvs, const char *key, uint8_t value) {
  return nvs_put(nvs, key, T_U8, value, NULL);
}
esp_err_t nvs_set_i16(nvs_handle_t nvs, const char *key, int16_t value) {
  return nvs_put(nvs, key, T_I16, (uint16_t)value, NULL);
}
esp_err_t nvs_set_u32(nvs_handle_t nvs, const char *key, uint32_t value) {
  return nvs_put(nvs, key, T_U32, value, NULL);
}
esp_err_t nvs_set_str(nvs_handle_t nvs, const char *key, const char *value) {
  return nvs_put(nvs, key, T_STR, 0, value);
}

static unsigned s_random_calls;

void esp_fill_random(void *buf, size_t len) {
  s_random_calls++;
  for (size_t i = 0; i < len; ++i) {
    ((uint8_t *)buf)[i] = (uint8_t)(i * 37 + 11);
  }
}

// Only its text is logged, and the stub of the log prints nothing.
const char *esp_err_to_name(esp_err_t err) {
  (void)err;
  return "error";
}

// --- Mutexes. ---

static unsigned s_held_mutexes;

SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *storage) {
  storage->held = false;
  return storage;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks) {
  if (mutex->held) {
    if (ticks == portMAX_DELAY) {
      printf("FAIL deadlock: waits for ever for a mutex that is held\n");
      exit(1);
    }
    return pdFALSE; // Timed out.
  }
  mutex->held = true;
  s_held_mutexes++;
  return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex) {
  CHECK(mutex->held);
  mutex->held = false;
  s_held_mutexes--;
  return pdTRUE;
}

static bool any_mutex_held(void) {
  return s_held_mutexes != 0;
}

// --- Tests. ---

static app_config_t s_cfg;

static void test_first_start(void) {
  CHECK(config_load(&s_cfg));
  CHECK(s_cfg.gps_interval_ms == 5000);
  CHECK(s_cfg.max_gps_age_s == 300);
  CHECK(s_cfg.config_window_s == 300);
  CHECK(s_cfg.display_off_s == 30);
  CHECK(s_cfg.scan_pct == BLE_SCAN_DEFAULT_PCT);
  CHECK(s_cfg.max_cameras == 1);
  CHECK(!s_cfg.track_log);
  CHECK(s_cfg.track_days == 7);
  CHECK(s_cfg.wifi_ssid[0] == '\0'); // No network: the hotspot starts.
  CHECK(strcmp(s_cfg.ap_ssid, "AlphaLoc") == 0);
  // The hotspot password is generated once, saved and not a known one.
  CHECK(strlen(s_cfg.ap_pass) == 12);
  CHECK(strspn(s_cfg.ap_pass, "abcdefghijkmnpqrstuvwxyz23456789") == 12);
  CHECK(config_ap_pass_is_generated(&s_cfg));
  const nvs_entry_t *saved = nvs_find(APP, "ap_gen");
  CHECK(saved && strcmp(saved->text, s_cfg.ap_pass) == 0);
  char first[CONFIG_STR_MAX_64];
  strcpy(first, s_cfg.ap_pass);
  CHECK(config_load(&s_cfg));
  CHECK(strcmp(s_cfg.ap_pass, first) == 0);
  CHECK(s_random_calls == 1);
}

static void test_validate_numbers(void) {
  static const struct {
    uint32_t in, want;
  } k_interval[] = {{0, 5000},     {999, 5000},     {1000, 1000},
                    {60000, 60000}, {60001, 5000}, {UINT32_MAX, 5000}},
    k_age[] = {{0, MAX_GPS_AGE_MIN_S},
               {MAX_GPS_AGE_MIN_S, MAX_GPS_AGE_MIN_S},
               {3600, 3600},
               {3601, 3600},
               {UINT32_MAX, 3600}},
    k_window[] = {{0, 60}, {59, 60}, {60, 60}, {3600, 3600}, {3601, 300}},
    k_display[] = {{0, 0}, {3600, 3600}, {3601, 30}},
    k_days[] = {{0, 7}, {1, 1}, {90, 90}, {91, 7}};
  app_config_t cfg;
  for (size_t i = 0; i < sizeof(k_interval) / sizeof(k_interval[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.gps_interval_ms = k_interval[i].in;
    config_validate(&cfg);
    CHECK(cfg.gps_interval_ms == k_interval[i].want);
  }
  for (size_t i = 0; i < sizeof(k_age) / sizeof(k_age[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.max_gps_age_s = k_age[i].in;
    config_validate(&cfg);
    CHECK(cfg.max_gps_age_s == k_age[i].want);
  }
  for (size_t i = 0; i < sizeof(k_window) / sizeof(k_window[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.config_window_s = k_window[i].in;
    config_validate(&cfg);
    CHECK(cfg.config_window_s == k_window[i].want);
  }
  for (size_t i = 0; i < sizeof(k_display) / sizeof(k_display[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.display_off_s = k_display[i].in;
    config_validate(&cfg);
    CHECK(cfg.display_off_s == k_display[i].want);
  }
  for (size_t i = 0; i < sizeof(k_days) / sizeof(k_days[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.track_days = k_days[i].in;
    config_validate(&cfg);
    CHECK(cfg.track_days == k_days[i].want);
  }
  static const int16_t k_offsets[][2] = {
      {-1441, 60}, {-1440, -1440}, {0, 0}, {1440, 1440}, {1441, 60}};
  for (size_t i = 0; i < sizeof(k_offsets) / sizeof(k_offsets[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.tz_offset_min = k_offsets[i][0];
    config_validate(&cfg);
    CHECK(cfg.tz_offset_min == k_offsets[i][1]);
  }
  config_set_defaults(&cfg);
  cfg.dst_offset_min = 1441;
  config_validate(&cfg);
  CHECK(cfg.dst_offset_min == 0);
  static const uint8_t k_scan[][2] = {
      {0, BLE_SCAN_DEFAULT_PCT}, {30, 30}, {50, BLE_SCAN_DEFAULT_PCT},
      {100, 100},                {255, BLE_SCAN_DEFAULT_PCT}};
  for (size_t i = 0; i < sizeof(k_scan) / sizeof(k_scan[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.scan_pct = k_scan[i][0];
    config_validate(&cfg);
    CHECK(cfg.scan_pct == k_scan[i][1]);
  }
  static const uint8_t k_cameras[][2] = {{0, 1}, {1, 1}, {2, 2}, {3, 1}};
  for (size_t i = 0; i < sizeof(k_cameras) / sizeof(k_cameras[0]); ++i) {
    config_set_defaults(&cfg);
    cfg.max_cameras = k_cameras[i][0];
    config_validate(&cfg);
    CHECK(cfg.max_cameras == k_cameras[i][1]);
  }
  config_validate(NULL); // Must not crash.
}

static void test_validate_strings(void) {
  app_config_t cfg;
  // Text without an end, as a damaged copy could have.
  config_set_defaults(&cfg);
  memset(cfg.camera_name_prefix, 'A', sizeof(cfg.camera_name_prefix));
  memset(cfg.camera_mac_prefix, 'A', sizeof(cfg.camera_mac_prefix));
  memset(cfg.tz_rule, 'A', sizeof(cfg.tz_rule));
  memset(cfg.wifi_ssid, 'A', sizeof(cfg.wifi_ssid));
  memset(cfg.wifi_pass, 'A', sizeof(cfg.wifi_pass));
  memset(cfg.ap_ssid, 'A', sizeof(cfg.ap_ssid));
  memset(cfg.ap_pass, 'A', sizeof(cfg.ap_pass));
  config_validate(&cfg);
  CHECK(strlen(cfg.camera_name_prefix) == sizeof(cfg.camera_name_prefix) - 1);
  CHECK(strlen(cfg.camera_mac_prefix) < sizeof(cfg.camera_mac_prefix));
  CHECK(cfg.tz_rule[0] == '\0'); // Not a rule.
  CHECK(strlen(cfg.wifi_ssid) == sizeof(cfg.wifi_ssid) - 1);
  CHECK(strlen(cfg.wifi_pass) == sizeof(cfg.wifi_pass) - 1);
  CHECK(strlen(cfg.ap_ssid) == sizeof(cfg.ap_ssid) - 1);
  CHECK(strlen(cfg.ap_pass) == sizeof(cfg.ap_pass) - 1);

  config_set_defaults(&cfg);
  strcpy(cfg.tz_rule, "CET-1CEST,M3.5.0,M10.5.0/3");
  cfg.ap_ssid[0] = '\0';
  config_validate(&cfg);
  CHECK(strcmp(cfg.tz_rule, "CET-1CEST,M3.5.0,M10.5.0/3") == 0);
  CHECK(strcmp(cfg.ap_ssid, "AlphaLoc") == 0);

  // WPA2 needs 8 characters. A shorter password becomes the generated one.
  config_set_defaults(&cfg);
  strcpy(cfg.ap_pass, "1234567");
  config_validate(&cfg);
  CHECK(config_ap_pass_is_generated(&cfg));
  strcpy(cfg.ap_pass, "12345678");
  config_validate(&cfg);
  CHECK(strcmp(cfg.ap_pass, "12345678") == 0);

  // Nothing would protect a track log without a hotspot password.
  config_set_defaults(&cfg);
  cfg.track_log = true;
  config_validate(&cfg);
  CHECK(cfg.track_log);
  cfg.ap_pass[0] = '\0';
  config_validate(&cfg);
  CHECK(!cfg.track_log);
  CHECK(cfg.ap_pass[0] == '\0'); // No password is the user's choice.

  // A MAC prefix that is not valid is kept, so that it matches no camera.
  config_set_defaults(&cfg);
  strcpy(cfg.camera_mac_prefix, "Sony");
  config_validate(&cfg);
  CHECK(strcmp(cfg.camera_mac_prefix, "Sony") == 0);
  strcpy(cfg.camera_mac_prefix, "aabbcc");
  config_validate(&cfg);
  CHECK(strcmp(cfg.camera_mac_prefix, "AA:BB:CC") == 0);
}

static void test_save_and_load(void) {
  app_config_t next;
  CHECK(config_get_snapshot(&s_cfg, &next));
  next.gps_interval_ms = 2000;
  next.max_gps_age_s = 600;
  next.config_window_s = 120;
  next.display_off_s = 0;
  next.scan_pct = 30;
  next.max_cameras = 2;
  next.track_log = true;
  next.track_days = 90;
  next.tz_offset_min = -300;
  next.dst_offset_min = 60;
  strcpy(next.tz_rule, "EST5EDT,M3.2.0,M11.1.0");
  strcpy(next.camera_name_prefix, "ILCE-7, ZV-E1");
  strcpy(next.camera_mac_prefix, "aa:bb, ccdd");
  // The longest WiFi name has 32 bytes.
  _Static_assert(sizeof(next.wifi_ssid) == 33 && sizeof(next.ap_ssid) == 33,
                 "SSID buffers must fit 32 bytes and a terminator");
  strcpy(next.wifi_ssid, "12345678901234567890123456789012");
  strcpy(next.wifi_pass, "network password");
  strcpy(next.ap_ssid, "abcdefghijklmnopqrstuvwxyzABCDEF");
  strcpy(next.ap_pass, "hotspot password");
  CHECK(config_apply(&s_cfg, &next));
  CHECK(!any_mutex_held());
  CHECK(strcmp(s_cfg.camera_mac_prefix, "AA:BB,CC:DD") == 0); // Applied validated.

  app_config_t loaded;
  CHECK(config_load(&loaded));
  CHECK(loaded.gps_interval_ms == 2000);
  CHECK(loaded.max_gps_age_s == 600);
  CHECK(loaded.config_window_s == 120);
  CHECK(loaded.display_off_s == 0);
  CHECK(loaded.scan_pct == 30);
  CHECK(loaded.max_cameras == 2);
  CHECK(loaded.track_log);
  CHECK(loaded.track_days == 90);
  CHECK(loaded.tz_offset_min == -300);
  CHECK(loaded.dst_offset_min == 60);
  CHECK(strcmp(loaded.tz_rule, "EST5EDT,M3.2.0,M11.1.0") == 0);
  CHECK(strcmp(loaded.camera_name_prefix, "ILCE-7, ZV-E1") == 0);
  CHECK(strcmp(loaded.camera_mac_prefix, "AA:BB,CC:DD") == 0);
  CHECK(strcmp(loaded.wifi_ssid, "12345678901234567890123456789012") == 0);
  CHECK(strcmp(loaded.wifi_pass, "network password") == 0);
  CHECK(strcmp(loaded.ap_ssid, "abcdefghijklmnopqrstuvwxyzABCDEF") == 0);
  CHECK(strcmp(loaded.ap_pass, "hotspot password") == 0);
  CHECK(!config_ap_pass_is_generated(&loaded));

  // A value out of range is saved as the valid one.
  next.config_window_s = 5;
  CHECK(config_apply(&s_cfg, &next));
  CHECK(s_cfg.config_window_s == 60);
  const nvs_entry_t *window = nvs_find(APP, "cfg_win_s");
  CHECK(window && window->number == 60);

  // A save that fails changes nothing in use.
  next.config_window_s = 900;
  s_nvs_fail_key = "ap_pass";
  CHECK(!config_apply(&s_cfg, &next));
  s_nvs_fail_key = NULL;
  CHECK(s_cfg.config_window_s == 60);
  CHECK(!any_mutex_held());

  CHECK(!config_apply(NULL, &next));
  CHECK(!config_apply(&s_cfg, NULL));
  CHECK(!config_get_snapshot(NULL, &next));
  CHECK(!config_get_snapshot(&s_cfg, NULL));
}

static uint32_t s_previous_display_off;

static void check_during_write(void) {
  app_config_t copy;
  bool read = config_get_snapshot(&s_cfg, &copy);
  CHECK(read);
  if (read) {
    CHECK(copy.display_off_s == s_previous_display_off);
  }
  // A second writer must still wait for the first writer to finish.
  app_config_t other;
  config_set_defaults(&other);
  CHECK(!config_save(&other));
  CHECK(!config_apply(&s_cfg, &other));
}

static void test_read_during_save(void) {
  app_config_t next;
  CHECK(config_get_snapshot(&s_cfg, &next));
  s_previous_display_off = next.display_off_s;
  next.display_off_s = 77;
  s_on_write = check_during_write;
  CHECK(config_apply(&s_cfg, &next));
  CHECK(!s_on_write && !any_mutex_held());
  CHECK(config_get_snapshot(&s_cfg, &next));
  CHECK(next.display_off_s == 77);

  // Saving without applying changes only the stored copy.
  s_previous_display_off = next.display_off_s;
  next.display_off_s = 88;
  s_on_write = check_during_write;
  CHECK(config_save(&next));
  CHECK(!s_on_write && !any_mutex_held());
  CHECK(s_cfg.display_off_s == 77);
  CHECK(config_load(&next));
  CHECK(next.display_off_s == 88);
}

static void test_old_settings(void) {
  app_config_t cfg;
  // The public defaults of earlier versions are no longer used.
  s_nvs_count = 0;
  nvs_put(APP, "wifi_ssid", T_STR, 0, "WiFi");
  nvs_put(APP, "wifi_pass", T_STR, 0, "changeme");
  nvs_put(APP, "ap_pass", T_STR, 0, "alphaloc1234");
  CHECK(config_load(&cfg));
  CHECK(cfg.wifi_ssid[0] == '\0' && cfg.wifi_pass[0] == '\0');
  CHECK(config_ap_pass_is_generated(&cfg));
  // A network that only has the old name is kept.
  s_nvs_count = 0;
  nvs_put(APP, "wifi_ssid", T_STR, 0, "WiFi");
  nvs_put(APP, "wifi_pass", T_STR, 0, "my own password");
  CHECK(config_load(&cfg));
  CHECK(strcmp(cfg.wifi_ssid, "WiFi") == 0);

  // Offsets saved before time zone rules existed, in their old type.
  s_nvs_count = 0;
  nvs_put(APP, "tz_off", T_U16, (uint16_t)-300, NULL);
  nvs_put(APP, "dst_off", T_U16, 60, NULL);
  CHECK(config_load(&cfg));
  CHECK(cfg.tz_offset_min == -300 && cfg.dst_offset_min == 60);
  CHECK(cfg.tz_rule[0] == '\0'); // Manual offsets stay in use.
  // The old default was Central European summer time: use the rule instead.
  s_nvs_count = 0;
  nvs_put(APP, "tz_off", T_I16, 60, NULL);
  nvs_put(APP, "dst_off", T_I16, 60, NULL);
  CHECK(config_load(&cfg));
  CHECK(strcmp(cfg.tz_rule, "CET-1CEST,M3.5.0,M10.5.0/3") == 0);

  // Values that do not fit are ignored or corrected, never copied too far.
  s_nvs_count = 0;
  char too_long[100];
  memset(too_long, 'n', sizeof(too_long) - 1);
  too_long[sizeof(too_long) - 1] = '\0';
  nvs_put(APP, "cam_name", T_STR, 0, too_long);
  nvs_put(APP, "wifi_ssid", T_STR, 0, too_long);
  nvs_put(APP, "ap_pass", T_STR, 0, "short");
  nvs_put(APP, "gps_int_ms", T_U32, 0, NULL);
  nvs_put(APP, "max_age_s", T_U32, 5, NULL); // Previous minimum.
  nvs_put(APP, "cfg_win_s", T_U32, 0, NULL);
  nvs_put(APP, "track_days", T_U32, 0, NULL);
  nvs_put(APP, "scan_pct", T_U8, 0, NULL);
  nvs_put(APP, "track_log", T_U8, 1, NULL);
  CHECK(config_load(&cfg));
  CHECK(cfg.camera_name_prefix[0] == '\0');
  CHECK(cfg.wifi_ssid[0] == '\0');
  CHECK(config_ap_pass_is_generated(&cfg));
  CHECK(cfg.gps_interval_ms == 5000);
  CHECK(cfg.max_gps_age_s == MAX_GPS_AGE_MIN_S);
  CHECK(cfg.config_window_s == 60);
  CHECK(cfg.track_days == 7);
  CHECK(cfg.scan_pct == BLE_SCAN_DEFAULT_PCT);
  CHECK(cfg.track_log);

  // Without storage, the defaults are used.
  s_nvs_missing = true;
  CHECK(!config_load(&cfg));
  s_nvs_missing = false;
  CHECK(cfg.config_window_s == 300);
  CHECK(strlen(cfg.ap_pass) == 12);
}

int main(void) {
  test_first_start();
  test_validate_numbers();
  test_validate_strings();
  test_save_and_load();
  test_read_during_save();
  test_old_settings();

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
