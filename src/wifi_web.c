#include "wifi_web.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ble_client.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "gps.h"
#include "timezone.h"
#include "web_logo.h"

#ifndef ALPHALOC_BATTERY_MONITOR
#define ALPHALOC_BATTERY_MONITOR 0
#endif

// A shorter window could close before anyone can connect, and without a window
// the setting could not be changed back.
#define CONFIG_WINDOW_MIN_S 60U

#if ALPHALOC_BATTERY_MONITOR
#include "battery.h"
#endif

static const char *TAG = "wifi_web";

static httpd_handle_t s_server;
static app_config_t *s_cfg;
static esp_netif_t *s_netif = NULL;
static esp_netif_t *s_netif_sta = NULL;
static esp_netif_t *s_netif_ap = NULL;

static void constellation_to_str(gps_constellation_t mask, char *out,
                                 size_t out_len) {
  snprintf(out, out_len, "%s%s%s%s",
           (mask & GPS_CONSTELLATION_GPS) ? "+gps" : "",
           (mask & GPS_CONSTELLATION_GLONASS) ? "+glonass" : "",
           (mask & GPS_CONSTELLATION_GALILEO) ? "+galileo" : "",
           (mask & GPS_CONSTELLATION_BEIDOU) ? "+beidou" : "");
  if (out[0] == '\0') {
    snprintf(out, out_len, "none");
  } else {
    memmove(out, out + 1, strlen(out)); // Drop the first '+'.
  }
}

static bool s_started;
static bool s_wifi_handlers_registered = false;
static int64_t s_sta_start_us = 0;
static bool s_ap_active = false;

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data);

#ifndef ALPHALOC_WIFI_STA_FALLBACK_TIMEOUT_MS
#define ALPHALOC_WIFI_STA_FALLBACK_TIMEOUT_MS 15000
#endif

#ifndef ALPHALOC_WIFI_RECONNECT_BACKOFF_MS
#define ALPHALOC_WIFI_RECONNECT_BACKOFF_MS 1500
#endif

static esp_timer_handle_t s_reconnect_timer = NULL;
static uint8_t s_sta_retry_count = 0;

static void wifi_cleanup_resources(void) {
  if (s_server) {
    httpd_stop(s_server);
    s_server = NULL;
  }
  if (s_reconnect_timer) {
    esp_timer_stop(s_reconnect_timer);
    esp_timer_delete(s_reconnect_timer);
    s_reconnect_timer = NULL;
  }
  esp_wifi_stop();
  esp_wifi_deinit();
  if (s_netif_sta) {
    esp_netif_destroy(s_netif_sta);
    s_netif_sta = NULL;
  }
  if (s_netif_ap) {
    esp_netif_destroy(s_netif_ap);
    s_netif_ap = NULL;
  }
  s_netif = NULL;
  if (s_wifi_handlers_registered) {
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                 &wifi_event_handler);
    s_wifi_handlers_registered = false;
  }
  esp_event_loop_delete_default();
  s_started = false;
  s_ap_active = false;
  s_sta_retry_count = 0;
}

static void wifi_reconnect_cb(void *arg) {
  (void)arg;
  if (s_started && !s_ap_active) {
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "WiFi reconnect start failed: %s", esp_err_to_name(err));
    }
  }
}

static bool start_softap(void) {
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  if (!s_netif_ap) {
    s_netif_ap = esp_netif_create_default_wifi_ap();
  }
  wifi_config_t wifi_cfg = {0};
  strncpy((char *)wifi_cfg.ap.ssid, cfg.ap_ssid,
          sizeof(wifi_cfg.ap.ssid) - 1);
  wifi_cfg.ap.ssid_len = strlen((char *)wifi_cfg.ap.ssid);
  strncpy((char *)wifi_cfg.ap.password, cfg.ap_pass,
          sizeof(wifi_cfg.ap.password) - 1);
  wifi_cfg.ap.authmode = strlen((char *)wifi_cfg.ap.password) == 0
                             ? WIFI_AUTH_OPEN
                             : WIFI_AUTH_WPA2_PSK;
  wifi_cfg.ap.max_connection = 4;

  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to switch to AP mode: %s", esp_err_to_name(err));
    return false;
  }
  err = esp_wifi_set_config(WIFI_IF_AP, &wifi_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to configure AP: %s", esp_err_to_name(err));
    return false;
  }
  s_ap_active = true;
  ESP_LOGI(TAG, "Started AP fallback: ssid=%s", cfg.ap_ssid);
  if (config_ap_pass_is_generated(&cfg)) {
    // Not a log message: release builds drop those, and this is the only way to
    // learn the password of a new device.
    printf("Hotspot \"%s\" password: %s\n", cfg.ap_ssid, cfg.ap_pass);
  }
  return true;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
  if (event_base != WIFI_EVENT) {
    return;
  }

  if (event_id == WIFI_EVENT_STA_CONNECTED) {
    s_sta_retry_count = 0;
    ESP_LOGI(TAG, "WiFi STA connected");
    return;
  }

  if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
    const wifi_event_sta_disconnected_t *disc =
        (const wifi_event_sta_disconnected_t *)event_data;
    unsigned reason = disc ? (unsigned)disc->reason : 0;
    int64_t elapsed_ms = 0;
    if (s_sta_start_us > 0) {
      elapsed_ms = (esp_timer_get_time() - s_sta_start_us) / 1000;
    }

    ESP_LOGW(TAG, "WiFi disconnected, reason=%u", reason);

    if (elapsed_ms >= ALPHALOC_WIFI_STA_FALLBACK_TIMEOUT_MS && !s_ap_active) {
      ESP_LOGW(TAG, "STA connect timed out, falling back to AP");
      start_softap();
      return;
    }

    if (s_reconnect_timer) {
      uint64_t delay_us =
          (uint64_t)ALPHALOC_WIFI_RECONNECT_BACKOFF_MS * 1000ULL;
      if (s_sta_retry_count < 5) {
        delay_us *= (uint64_t)(s_sta_retry_count + 1);
        s_sta_retry_count++;
      }
      esp_timer_stop(s_reconnect_timer);
      esp_timer_start_once(s_reconnect_timer, delay_us);
    }
  }
}

static bool parse_i16_range(const char *value, int16_t min, int16_t max,
                            int16_t *out) {
  if (!value || value[0] == '\0') {
    return false;
  }
  char *end = NULL;
  long v = strtol(value, &end, 10);
  if (end == value || *end != '\0' || v < min || v > max) {
    return false;
  }
  *out = (int16_t)v;
  return true;
}

static bool parse_u32_range(const char *value, uint32_t min, uint32_t max,
                            uint32_t *out) {
  if (!value || value[0] == '\0') {
    return false;
  }
  char *end = NULL;
  unsigned long v = strtoul(value, &end, 10);
  if (end == value || *end != '\0' || v < min || v > max) {
    return false;
  }
  *out = (uint32_t)v;
  return true;
}

static bool url_decode(char *dst, const char *src, size_t src_len,
                        size_t dst_len) {
  if (dst_len == 0) {
    return false;
  }
  size_t di = 0;
  for (size_t si = 0; si < src_len; ++si) {
    if (di + 1 >= dst_len) {
      return false;
    }
    if (src[si] == '+') {
      dst[di++] = ' ';
    } else if (src[si] == '%') {
      if (src_len - si < 3 ||
          !isxdigit((unsigned char)src[si + 1]) ||
          !isxdigit((unsigned char)src[si + 2])) {
        return false;
      }
      char hex[3] = {src[si + 1], src[si + 2], '\0'};
      char decoded = (char)strtoul(hex, NULL, 16);
      if (decoded == '\0') {
        return false;
      }
      dst[di++] = decoded;
      si += 2;
    } else {
      dst[di++] = src[si];
    }
  }
  dst[di] = '\0';
  return true;
}

typedef enum {
  FORM_MISSING,
  FORM_PRESENT,
  FORM_INVALID,
} form_result_t;

static form_result_t form_get(const char *body, const char *key, char *out,
                              size_t out_len) {
  if (!out || out_len == 0) {
    return FORM_INVALID;
  }
  out[0] = '\0';
  const char *p = body;
  size_t key_len = strlen(key);
  while (p && *p) {
    const char *amp = strchr(p, '&');
    const char *end = amp ? amp : p + strlen(p);
    const char *eq = memchr(p, '=', (size_t)(end - p));
    size_t klen = (size_t)((eq ? eq : end) - p);
    if (klen == key_len && strncmp(p, key, key_len) == 0) {
      if (!eq) {
        return FORM_INVALID;
      }
      size_t vlen = (size_t)(end - eq - 1);
      if (!url_decode(out, eq + 1, vlen, out_len)) {
        out[0] = '\0';
        return FORM_INVALID;
      }
      return FORM_PRESENT;
    }
    if (!amp) {
      break;
    }
    p = amp + 1;
  }
  return FORM_MISSING;
}

// Reads a password field and its "no password" checkbox. The page never shows
// saved passwords, so an empty field keeps the current one.
static bool form_get_password(const char *body, const char *key,
                              const char *clear_key, char *pass,
                              size_t pass_len) {
  char value[CONFIG_STR_MAX_64];
  char clear[4];
  form_result_t result = form_get(body, key, value, sizeof(value));
  form_result_t clear_result = form_get(body, clear_key, clear, sizeof(clear));
  if (result == FORM_INVALID || clear_result == FORM_INVALID) {
    return false;
  }
  if (clear_result == FORM_PRESENT) {
    if (value[0] != '\0') {
      return false;
    }
    pass[0] = '\0';
  } else if (value[0] != '\0') {
    strncpy(pass, value, pass_len - 1);
    pass[pass_len - 1] = '\0';
  }
  return true;
}

// Browsers name the page that submitted a form in the Origin header. Reject
// forms on other websites; clients that are not browsers may omit the header.
static bool is_same_origin(httpd_req_t *req) {
  static const char k_scheme[] = "http://";
  char origin[128];
  esp_err_t err =
      httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
  if (err == ESP_ERR_NOT_FOUND) {
    return true;
  }
  char host[128];
  return err == ESP_OK &&
         httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) ==
             ESP_OK &&
         strncasecmp(origin, k_scheme, strlen(k_scheme)) == 0 &&
         strcasecmp(origin + strlen(k_scheme), host) == 0;
}

static void html_escape_attr(char *dst, size_t dst_len, const char *src) {
  size_t di = 0;
  if (!dst || dst_len == 0) {
    return;
  }
  if (!src) {
    dst[0] = '\0';
    return;
  }
  for (size_t si = 0; src[si] != '\0' && di + 1 < dst_len; ++si) {
    const char *rep = NULL;
    switch (src[si]) {
    case '&':
      rep = "&amp;";
      break;
    case '"':
      rep = "&quot;";
      break;
    case '<':
      rep = "&lt;";
      break;
    case '>':
      rep = "&gt;";
      break;
    default:
      dst[di++] = src[si];
      continue;
    }
    size_t rep_len = strlen(rep);
    if (di + rep_len >= dst_len) {
      break;
    }
    memcpy(dst + di, rep, rep_len);
    di += rep_len;
  }
  dst[di] = '\0';
}

// Zones offered in the web page. Other places can use manual offsets.
static const struct {
  const char *name;
  const char *rule;
} k_zones[] = {
    {"Central Europe (Zurich, Berlin, Paris)", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"UK, Ireland, Portugal", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Eastern Europe (Athens, Helsinki, Kyiv)", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"UTC, Iceland", "UTC0"},
    {"Turkey, Moscow, East Africa", "<+03>-3"},
    {"Israel", "IST-2IDT,M3.4.4/26,M10.5.0"},
    {"South Africa", "SAST-2"},
    {"Dubai", "<+04>-4"},
    {"India", "IST-5:30"},
    {"Nepal", "<+0545>-5:45"},
    {"Thailand, Vietnam", "<+07>-7"},
    {"China, Singapore, Perth", "<+08>-8"},
    {"Japan, Korea", "JST-9"},
    {"Adelaide", "ACST-9:30ACDT,M10.1.0,M4.1.0/3"},
    {"Brisbane", "AEST-10"},
    {"Sydney, Melbourne", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"New Zealand", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
    {"Newfoundland", "NST3:30NDT,M3.2.0,M11.1.0"},
    {"Atlantic Canada", "AST4ADT,M3.2.0,M11.1.0"},
    {"US Eastern, Ontario, Quebec", "EST5EDT,M3.2.0,M11.1.0"},
    {"US Central", "CST6CDT,M3.2.0,M11.1.0"},
    {"US Mountain", "MST7MDT,M3.2.0,M11.1.0"},
    {"Arizona, British Columbia", "MST7"},
    {"US Pacific", "PST8PDT,M3.2.0,M11.1.0"},
    {"Alaska", "AKST9AKDT,M3.2.0,M11.1.0"},
    {"Hawaii", "HST10"},
    {"Mexico City, Alberta", "CST6"},
    {"Colombia, Peru, Manitoba", "EST5"},
    {"Eastern Brazil, Argentina", "<-03>3"},
    {"Chile", "<-04>4<-03>,M9.1.6/24,M4.1.6/24"},
};

// Returns malloc'ed <option> elements with the current rule selected, or NULL.
static char *render_zone_options(const char *current) {
  const size_t len = 4096;
  char *out = malloc(len);
  if (!out) {
    return NULL;
  }
  const size_t count = sizeof(k_zones) / sizeof(k_zones[0]);
  bool listed = current[0] == '\0';
  int written =
      snprintf(out, len, "<option value=\"\"%s>Manual offsets</option>",
               listed ? " selected" : "");
  // One extra round keeps a saved rule that is not in the list.
  for (size_t i = 0; i <= count; ++i) {
    if (written < 0 || (size_t)written >= len) {
      free(out);
      return NULL;
    }
    if (i == count && listed) {
      break;
    }
    const char *rule = i < count ? k_zones[i].rule : current;
    bool selected = i < count ? strcmp(rule, current) == 0 : true;
    listed = listed || selected;
    char value[CONFIG_STR_MAX_64 * 6];
    html_escape_attr(value, sizeof(value), rule);
    int n = snprintf(out + written, len - (size_t)written,
                     "<option value=\"%s\"%s>%s</option>", value,
                     selected ? " selected" : "",
                     i < count ? k_zones[i].name : value);
    written = n < 0 ? n : written + n;
  }
  if (written < 0 || (size_t)written >= len) {
    free(out);
    return NULL;
  }
  return out;
}

static esp_err_t handle_root(httpd_req_t *req) {
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  const size_t page_len = 10240;
  char *page = malloc(page_len);
  if (!page) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "No memory");
  }
  gps_status_t gps_status = {0};
  char gps_const_str[32] = "n/a";
  if (gps_get_status(&gps_status)) {
    constellation_to_str(gps_status.constellations, gps_const_str,
                         sizeof(gps_const_str));
  }
  bool cam_connected = ble_client_is_connected();
  bool cam_bonded = ble_client_is_bonded();
  bool cam_accepting = ble_client_is_accepting_location();
  const char *cam_dot_class = "dot-red";
  if (cam_connected) {
    cam_dot_class = !cam_bonded      ? "dot-blue"
                    : !cam_accepting ? "dot-yellow"
                                     : "dot-green";
  }
  const char *cam_conn_str = cam_connected ? "connected" : "disconnected";
  const char *cam_bond_str = !cam_bonded      ? "not bonded"
                             : !cam_accepting ? "bonded, location not accepted"
                                              : "bonded";
  const char *gps_dot_class = !gps_status.has_lock  ? "dot-red"
                              : gps_status.weak_fix ? "dot-yellow"
                                                    : "dot-green";
  const char *gps_lock_str = !gps_status.has_lock  ? "no lock"
                             : gps_status.weak_fix ? "weak fix"
                                                   : "lock";
#if ALPHALOC_BATTERY_MONITOR
  battery_status_t bat = {0};
  bool bat_ok = battery_get_status(&bat) && bat.valid;
  const char *bat_dot_class = "dot-gray";
  char bat_text[64] = "Battery: n/a";
  if (bat_ok) {
    if (bat.percent > 50.0f) {
      bat_dot_class = "dot-green";
    } else if (bat.percent > 30.0f) {
      bat_dot_class = "dot-yellow";
    } else {
      bat_dot_class = "dot-red";
    }
    snprintf(bat_text, sizeof(bat_text), "Battery: %.0f%% (%.2fV)",
             (double)bat.percent, (double)bat.voltage_v);
  }
#endif
  char camera_name[CONFIG_STR_MAX_32 * 6];
  char camera_mac[CONFIG_STR_MAX_18 * 6];
  char wifi_ssid[CONFIG_STR_MAX_32 * 6];
  char ap_ssid[CONFIG_STR_MAX_32 * 6];
  html_escape_attr(camera_name, sizeof(camera_name), cfg.camera_name_prefix);
  html_escape_attr(camera_mac, sizeof(camera_mac), cfg.camera_mac_prefix);
  html_escape_attr(wifi_ssid, sizeof(wifi_ssid), cfg.wifi_ssid);
  html_escape_attr(ap_ssid, sizeof(ap_ssid), cfg.ap_ssid);
  const char *wifi_pass_hint = cfg.wifi_pass[0] ? "Unchanged" : "None";
  const char *ap_pass_hint = cfg.ap_pass[0] ? "Unchanged" : "None";
  char *zone_options = render_zone_options(cfg.tz_rule);
  if (!zone_options) {
    free(page);
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "No memory");
  }
  int written = snprintf(
      page, page_len,
      "<!doctype html><html><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
      "<title>AlphaLoc Config</title>" WEB_ICON
      "<style>body{font-family:Arial,sans-serif;margin:24px;max-width:560px;}"
      "h2{margin:0 0 16px;font-size:20px;font-weight:400;color:#5a6068;}"
      "h2 svg{margin:0 12px -9px 0;}"  // Lines up the logo and the text.
      ".statusbar{display:flex;flex-wrap:wrap;gap:10px 14px;align-items:center;"
      "margin:10px 0 16px;padding:8px 10px;border:1px solid #ddd;border-radius:8px;"
      "background:#f6f8fb;font-size:14px;}"
      ".statuslabel{font-weight:600;margin-right:2px;}"
      ".statusitem{display:flex;align-items:center;gap:6px;white-space:nowrap;}"
      ".dot{width:10px;height:10px;border-radius:50%%;display:inline-block;}"
      ".dot-green{background:#2e9a44;}.dot-red{background:#d9534f;}.dot-blue{background:#2f6fdb;}"
      ".dot-yellow{background:#f0b429;}.dot-gray{background:#9aa3af;}"
      "label{display:block;margin:12px 0 "
      "4px;}input,select{width:100%%;padding:8px;margin-bottom:8px;}"
      "input[type=checkbox]{width:auto;margin:0 6px 0 0;}button{"
      "padding:10px 14px;}</style>"
      "</head><body><h2>" WEB_LOGO "Config</h2>"
      "<div class=\"statusbar\">"
      "<span class=\"statuslabel\">Status</span>"
      "<div class=\"statusitem\"><span class=\"dot %s\"></span>"
      "<span>GPS: %s, %u sats, %s</span></div>"
      "<div class=\"statusitem\"><span class=\"dot %s\"></span>"
      "<span>Camera: %s, %s</span></div>"
#if ALPHALOC_BATTERY_MONITOR
      "<div class=\"statusitem\"><span class=\"dot %s\"></span>"
      "<span>%s</span></div>"
#endif
      "</div>"
      "<form method=\"POST\" action=\"/save\">"
      "<label>Camera name prefix</label><input name=\"cam_name\" value=\"%s\">"
      "<label>Camera MAC prefix</label><input name=\"cam_mac\" value=\"%s\">"
      "<label>Time zone (daylight saving is automatic)</label>"
      "<select name=\"tz_rule\">%s</select>"
      "<label>Manual TZ offset (minutes, only with Manual offsets)</label>"
      "<input name=\"tz\" value=\"%d\">"
      "<label>Manual DST offset (minutes, only with Manual offsets)</label>"
      "<input name=\"dst\" value=\"%d\">"
      "<label>WiFi SSID (STA)</label><input name=\"wifi_ssid\" value=\"%s\">"
      "<label>New WiFi pass (STA)</label><input name=\"wifi_pass\" "
      "autocomplete=\"off\" placeholder=\"%s\">"
      "<label><input type=\"checkbox\" name=\"wifi_pass_clear\" value=\"1\">"
      "No WiFi pass (open network)</label>"
      "<label>AP SSID</label><input name=\"ap_ssid\" value=\"%s\">"
      "<label>New AP pass (at least 8 characters)</label>"
      "<input name=\"ap_pass\" autocomplete=\"off\" placeholder=\"%s\">"
      "<label><input type=\"checkbox\" name=\"ap_pass_clear\" value=\"1\">"
      "No AP pass (anyone nearby can join)</label>"
      "<label>Max GPS age (seconds)</label><input name=\"max_age_s\" "
      "value=\"%u\">"
      "<label>Send interval (seconds, %u to %u)</label>"
      "<input name=\"interval_s\" value=\"%u\">"
      "<label>Config window after power-on (seconds, %u to %u)</label>"
      "<input name=\"cfg_win_s\" value=\"%u\">"
      "<button type=\"submit\">Save</button>"
      "</form>"
      "<p>Reboot the device after saving to apply network and "
      "config window changes.</p>"
      "</body></html>",
      gps_dot_class, gps_lock_str, (unsigned)gps_status.satellites,
      gps_const_str, cam_dot_class, cam_conn_str, cam_bond_str,
#if ALPHALOC_BATTERY_MONITOR
      bat_dot_class, bat_text,
#endif
      camera_name, camera_mac, zone_options, (int)cfg.tz_offset_min,
      (int)cfg.dst_offset_min,
      wifi_ssid, wifi_pass_hint, ap_ssid, ap_pass_hint,
      (unsigned)cfg.max_gps_age_s, GPS_INTERVAL_MIN_MS / 1000,
      GPS_INTERVAL_MAX_MS / 1000, (unsigned)(cfg.gps_interval_ms / 1000),
      CONFIG_WINDOW_MIN_S, CONFIG_WINDOW_MAX_S, (unsigned)cfg.config_window_s);
  free(zone_options);
  if (written < 0 || (size_t)written >= page_len) {
    free(page);
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Page too large");
  }

  httpd_resp_set_type(req, "text/html");
  esp_err_t res = httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
  free(page);
  return res;
}

static esp_err_t handle_save(httpd_req_t *req) {
  if (!is_same_origin(req)) {
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                               "Request from another website");
  }
  // Maximum-length strings and normal numeric fields fit when percent-encoded.
  char body[1024];
  if (req->content_len >= sizeof(body)) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Request too large");
  }
  size_t total = 0;
  while (total < req->content_len) {
    int recv = httpd_req_recv(req, body + total, req->content_len - total);
    if (recv <= 0) {
      return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data");
    }
    total += (size_t)recv;
  }
  if (total == 0) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data");
  }
  if (memchr(body, '\0', total)) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid form data");
  }
  body[total] = '\0';

  app_config_t next;
  if (!config_get_snapshot(s_cfg, &next)) {
    next = *s_cfg;
    config_validate(&next);
  }

  char value[CONFIG_STR_MAX_64];
  form_result_t result = form_get(body, "cam_name", value,
                                  sizeof(next.camera_name_prefix));
  if (result == FORM_INVALID) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid camera name prefix field");
  }
  if (result == FORM_PRESENT) {
    strncpy(next.camera_name_prefix, value, sizeof(next.camera_name_prefix) - 1);
    next.camera_name_prefix[sizeof(next.camera_name_prefix) - 1] = '\0';
  }

  result = form_get(body, "cam_mac", value, sizeof(next.camera_mac_prefix));
  if (result == FORM_INVALID) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid camera MAC prefix field");
  }
  if (result == FORM_PRESENT) {
    strncpy(next.camera_mac_prefix, value, sizeof(next.camera_mac_prefix) - 1);
    next.camera_mac_prefix[sizeof(next.camera_mac_prefix) - 1] = '\0';
  }

  result = form_get(body, "tz_rule", value, sizeof(next.tz_rule));
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT && value[0] != '\0' &&
       !timezone_rule_valid(value))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid time zone field");
  }
  if (result == FORM_PRESENT) {
    strncpy(next.tz_rule, value, sizeof(next.tz_rule) - 1);
    next.tz_rule[sizeof(next.tz_rule) - 1] = '\0';
  }

  result = form_get(body, "tz", value, sizeof(value));
  int16_t tz = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT && !parse_i16_range(value, -1440, 1440, &tz))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid TZ field");
  }
  if (result == FORM_PRESENT) {
    next.tz_offset_min = tz;
  }

  result = form_get(body, "dst", value, sizeof(value));
  int16_t dst = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT && !parse_i16_range(value, -1440, 1440, &dst))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid DST field");
  }
  if (result == FORM_PRESENT) {
    next.dst_offset_min = dst;
  }

  result = form_get(body, "wifi_ssid", value, sizeof(next.wifi_ssid));
  if (result == FORM_INVALID) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid WiFi SSID field");
  }
  if (result == FORM_PRESENT && value[0] != '\0') {
    strncpy(next.wifi_ssid, value, sizeof(next.wifi_ssid) - 1);
    next.wifi_ssid[sizeof(next.wifi_ssid) - 1] = '\0';
  }

  if (!form_get_password(body, "wifi_pass", "wifi_pass_clear", next.wifi_pass,
                         sizeof(next.wifi_pass))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid WiFi password field");
  }

  result = form_get(body, "ap_ssid", value, sizeof(next.ap_ssid));
  if (result == FORM_INVALID) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid AP SSID field");
  }
  if (result == FORM_PRESENT && value[0] != '\0') {
    strncpy(next.ap_ssid, value, sizeof(next.ap_ssid) - 1);
    next.ap_ssid[sizeof(next.ap_ssid) - 1] = '\0';
  }

  // WPA2 needs 8 characters; config_validate() would replace a shorter one.
  if (!form_get_password(body, "ap_pass", "ap_pass_clear", next.ap_pass,
                         sizeof(next.ap_pass)) ||
      (next.ap_pass[0] != '\0' && strlen(next.ap_pass) < 8)) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid AP password field");
  }

  result = form_get(body, "max_age_s", value, sizeof(value));
  uint32_t max_age = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT && !parse_u32_range(value, 0, 86400, &max_age))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid max GPS age field");
  }
  if (result == FORM_PRESENT) {
    next.max_gps_age_s = max_age;
  }

  result = form_get(body, "interval_s", value, sizeof(value));
  uint32_t interval = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       !parse_u32_range(value, GPS_INTERVAL_MIN_MS / 1000,
                        GPS_INTERVAL_MAX_MS / 1000, &interval))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid send interval field");
  }
  if (result == FORM_PRESENT) {
    next.gps_interval_ms = interval * 1000;
  }

  result = form_get(body, "cfg_win_s", value, sizeof(value));
  uint32_t window = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       !parse_u32_range(value, CONFIG_WINDOW_MIN_S, CONFIG_WINDOW_MAX_S,
                        &window))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid config window field");
  }
  if (result == FORM_PRESENT) {
    next.config_window_s = window;
  }

  if (!config_apply(s_cfg, &next)) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Save failed");
  }
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_sendstr(req, "Saved. Reboot to apply WiFi and config window "
                                 "changes.\n");
}

void wifi_web_start(app_config_t *cfg) {
  if (s_started) {
    return;
  }
  s_cfg = cfg;

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  ESP_ERROR_CHECK(
      esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                 &wifi_event_handler, NULL));
  s_wifi_handlers_registered = true;
  s_netif_sta = esp_netif_create_default_wifi_sta();
  s_netif = s_netif_sta;

  wifi_init_config_t cfg_init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg_init));

  const esp_timer_create_args_t reconnect_timer_args = {
      .callback = wifi_reconnect_cb,
      .arg = NULL,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "wifi_reconnect",
      .skip_unhandled_events = true,
  };
  if (esp_timer_create(&reconnect_timer_args, &s_reconnect_timer) != ESP_OK) {
    ESP_LOGW(TAG, "Failed to create WiFi reconnect timer");
  }

  app_config_t cfg_snapshot;
  if (!config_get_snapshot(s_cfg, &cfg_snapshot)) {
    cfg_snapshot = *s_cfg;
    config_validate(&cfg_snapshot);
  }
  wifi_config_t wifi_cfg = {0};
  strncpy((char *)wifi_cfg.sta.ssid, cfg_snapshot.wifi_ssid,
          sizeof(wifi_cfg.sta.ssid) - 1);
  strncpy((char *)wifi_cfg.sta.password, cfg_snapshot.wifi_pass,
          sizeof(wifi_cfg.sta.password) - 1);
  esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to set WiFi STA mode: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }
  err = esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to configure WiFi STA: %s", esp_err_to_name(err));
    if (!start_softap()) {
      wifi_cleanup_resources();
      return;
    }
  }

  err = esp_wifi_start();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to start WiFi: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }
  err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Failed to enable WiFi power save: %s", esp_err_to_name(err));
  }
  s_sta_start_us = esp_timer_get_time();
  if (!s_ap_active) {
    err = esp_wifi_connect();
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "WiFi connect start failed: %s", esp_err_to_name(err));
    }
  }

  httpd_config_t server_cfg = HTTPD_DEFAULT_CONFIG();
  server_cfg.uri_match_fn = httpd_uri_match_wildcard;
  server_cfg.stack_size = 8192;
  err = httpd_start(&s_server, &server_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }

  httpd_uri_t root = {
      .uri = "/", .method = HTTP_GET, .handler = handle_root, .user_ctx = NULL};
  httpd_uri_t save = {.uri = "/save",
                      .method = HTTP_POST,
                      .handler = handle_save,
                      .user_ctx = NULL};
  err = httpd_register_uri_handler(s_server, &root);
  if (err == ESP_OK) {
    err = httpd_register_uri_handler(s_server, &save);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "HTTP route registration failed: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }

  s_started = true;
  ESP_LOGI(TAG, "WiFi web started");
}

void wifi_web_stop(void) {
  if (!s_started) {
    return;
  }
  wifi_cleanup_resources();
  ESP_LOGI(TAG, "WiFi web stopped");
}
