#include "wifi_web.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ble_client.h"
#include "ble_scan.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "mbedtls/base64.h"
#include "timezone.h"
#include "track.h"
#include "web_form.h"
#include "web_logo.h"

#ifndef ALPHALOC_BATTERY_MONITOR
#define ALPHALOC_BATTERY_MONITOR 0
#endif

#if ALPHALOC_BATTERY_MONITOR
#include "battery.h"
#endif

#define STATUS_LEN 1440
// The page asks for the status every 3 seconds while it is visible.
#define IN_USE_TIMEOUT_S 30U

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

static atomic_bool s_started;
static bool s_wifi_handlers_registered = false;
static int64_t s_fallback_deadline_us;
static atomic_bool s_ap_active = false;
static _Atomic uint32_t s_address;        // IPv4 address, 0 for none.
static _Atomic uint32_t s_last_request_s; // Since boot, 0 for none.

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data);

#ifndef ALPHALOC_WIFI_STA_FALLBACK_TIMEOUT_MS
#define ALPHALOC_WIFI_STA_FALLBACK_TIMEOUT_MS 15000
#endif

#ifndef ALPHALOC_WIFI_RECONNECT_BACKOFF_MS
#define ALPHALOC_WIFI_RECONNECT_BACKOFF_MS 1500
#endif

static esp_timer_handle_t s_reconnect_timer = NULL;
static esp_timer_handle_t s_fallback_timer;
static ESP_EVENT_DEFINE_BASE(ALPHALOC_WIFI_EVENT);
enum { WIFI_RECONNECT, WIFI_FALLBACK };
static uint8_t s_sta_retry_count = 0;

static void wifi_cleanup_resources(void) {
  // First, because the handler uses what is freed below. This waits until a
  // running handler is done.
  if (s_wifi_handlers_registered) {
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                 &wifi_event_handler);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                 &wifi_event_handler);
    esp_event_handler_unregister(ALPHALOC_WIFI_EVENT, ESP_EVENT_ANY_ID,
                                 &wifi_event_handler);
    s_wifi_handlers_registered = false;
  }
  // Finish any in-flight event posts before deleting the default event loop.
  if (s_reconnect_timer) {
    esp_timer_stop_blocking(s_reconnect_timer, portMAX_DELAY);
    esp_timer_delete(s_reconnect_timer);
    s_reconnect_timer = NULL;
  }
  if (s_fallback_timer) {
    esp_timer_stop_blocking(s_fallback_timer, portMAX_DELAY);
    esp_timer_delete(s_fallback_timer);
    s_fallback_timer = NULL;
  }
  s_fallback_deadline_us = 0;
  // Stop incoming traffic before httpd_stop() waits for pending requests.
  // Otherwise a slow client can keep the server busy indefinitely.
  esp_wifi_stop();
  if (s_server) {
    httpd_stop(s_server);
    s_server = NULL;
  }
  esp_wifi_deinit();
  // Also detaches the default event handlers, which may still have to handle
  // the stop.
  if (s_netif_sta) {
    esp_netif_destroy_default_wifi(s_netif_sta);
    s_netif_sta = NULL;
  }
  if (s_netif_ap) {
    esp_netif_destroy_default_wifi(s_netif_ap);
    s_netif_ap = NULL;
  }
  s_netif = NULL;
  esp_event_loop_delete_default();
  s_started = false;
  s_ap_active = false;
  s_sta_retry_count = 0;
  atomic_store(&s_address, 0);
}

// Serialize reconnects and the switch to the hotspot on the WiFi event task.
static void wifi_timer_cb(void *arg) {
  esp_err_t err = esp_event_post(ALPHALOC_WIFI_EVENT, (intptr_t)arg, NULL, 0, 0);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "WiFi timer event not queued: %s", esp_err_to_name(err));
  }
}

static void start_fallback_deadline(void) {
  const int64_t timeout_us = ALPHALOC_WIFI_STA_FALLBACK_TIMEOUT_MS * 1000LL;
  s_fallback_deadline_us = esp_timer_get_time() + timeout_us;
  // Repeat only while waiting, in case the event queue was full or AP startup
  // failed. A disconnect also checks the deadline if the timer is unavailable.
  if (s_fallback_timer) {
    esp_err_t err = esp_timer_start_periodic(s_fallback_timer, timeout_us);
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "WiFi fallback timer failed: %s", esp_err_to_name(err));
    }
  }
}

static void stop_sta_retries(void) {
  s_fallback_deadline_us = 0;
  s_sta_retry_count = 0;
  if (s_fallback_timer) {
    esp_timer_stop(s_fallback_timer);
  }
  if (s_reconnect_timer) {
    esp_timer_stop(s_reconnect_timer);
  }
}

static bool start_softap(void) {
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    ESP_LOGE(TAG, "Hotspot settings unavailable");
    return false;
  }
  if (!s_netif_ap) {
    s_netif_ap = esp_netif_create_default_wifi_ap();
    if (!s_netif_ap) {
      ESP_LOGE(TAG, "Failed to create AP interface");
      return false;
    }
  }
  wifi_config_t wifi_cfg = {0};
  // A full-length SSID occupies all 32 bytes in the driver.
  size_t ssid_len = strnlen(cfg.ap_ssid, sizeof(wifi_cfg.ap.ssid));
  memcpy(wifi_cfg.ap.ssid, cfg.ap_ssid, ssid_len);
  wifi_cfg.ap.ssid_len = (uint8_t)ssid_len;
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
    // Do not leave the driver serving a hotspot with unknown settings.
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to restore station mode: %s", esp_err_to_name(err));
    }
    return false;
  }
  s_ap_active = true;
  stop_sta_retries();
  esp_netif_ip_info_t ip;
  if (esp_netif_get_ip_info(s_netif_ap, &ip) == ESP_OK) {
    atomic_store(&s_address, ip.ip.addr);
  }
  ESP_LOGI(TAG, "Started AP fallback: ssid=%s", cfg.ap_ssid);
  return true;
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
  (void)arg;
  if (s_ap_active) {
    return; // Late station events must not replace the hotspot address.
  }
  if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    const ip_event_got_ip_t *got_ip = (const ip_event_got_ip_t *)event_data;
    if (got_ip->ip_info.ip.addr != 0) {
      atomic_store(&s_address, got_ip->ip_info.ip.addr);
      stop_sta_retries();
    }
    return;
  }
  if (event_base == ALPHALOC_WIFI_EVENT) {
    if (!s_fallback_deadline_us) {
      return; // The station already has an address.
    }
    if (event_id == WIFI_FALLBACK &&
        esp_timer_get_time() >= s_fallback_deadline_us) {
      ESP_LOGW(TAG, "No IP address in time, falling back to AP");
      start_softap();
    } else if (event_id == WIFI_RECONNECT && s_sta_retry_count) {
      esp_err_t err = esp_wifi_connect();
      if (err != ESP_OK) {
        ESP_LOGW(TAG, "WiFi reconnect start failed: %s", esp_err_to_name(err));
      }
    }
    return;
  }
  if (event_base != WIFI_EVENT) {
    return;
  }

  if (event_id == WIFI_EVENT_STA_CONNECTED) {
    // Association alone does not make the page reachable. Wait for DHCP.
    s_sta_retry_count = 0;
    ESP_LOGI(TAG, "WiFi STA connected");
    return;
  }

  if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
    const wifi_event_sta_disconnected_t *disc =
        (const wifi_event_sta_disconnected_t *)event_data;
    unsigned reason = disc ? (unsigned)disc->reason : 0;
    atomic_store(&s_address, 0);
    // A lost connection gets the full time to come back, as at power-on.
    if (!s_fallback_deadline_us) {
      start_fallback_deadline();
    }

    ESP_LOGW(TAG, "WiFi disconnected, reason=%u", reason);

    if (esp_timer_get_time() >= s_fallback_deadline_us && start_softap()) {
      return;
    }

    if (s_reconnect_timer) {
      uint64_t delay_us =
          (uint64_t)ALPHALOC_WIFI_RECONNECT_BACKOFF_MS * 1000ULL;
      if (s_sta_retry_count < 5) {
        s_sta_retry_count++;
      }
      esp_timer_stop(s_reconnect_timer);
      esp_err_t err = esp_timer_start_once(s_reconnect_timer,
                                            delay_us * s_sta_retry_count);
      if (err != ESP_OK) {
        ESP_LOGW(TAG, "WiFi retry timer failed: %s", esp_err_to_name(err));
      }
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

// Close the connection on unexpected bodies. Returning ESP_OK would make
// the server drain the rest of the request before closing.
static bool body_unexpected(httpd_req_t *req, size_t max_len) {
  if (req->content_len <= max_len) {
    return false;
  }
  httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Request too large");
  return true;
}

// Rejects requests that other websites can make a browser send, and answers
// them. The Host header has to be the address of this device: another website
// can point its own name here (DNS rebinding) and could then read the page.
// Browsers name the page that sent a form in the Origin header; clients that
// are not browsers may omit it.
static bool reject_foreign_request(httpd_req_t *req) {
  char address[16];
  char host[32];
  wifi_web_get_address(address, sizeof(address));
  if (address[0] == '\0' ||
      httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
      strcmp(host, address) != 0) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                        "Open this page by its IP address");
    return true;
  }
  char origin[48];
  char own_origin[48];
  snprintf(own_origin, sizeof(own_origin), "http://%s", address);
  esp_err_t err =
      httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin));
  if (err != ESP_ERR_NOT_FOUND &&
      (err != ESP_OK || strcasecmp(origin, own_origin) != 0)) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                        "Request from another website");
    return true;
  }
  return false;
}

// Compares without telling from the time how much was right.
static bool password_equal(const char *a, const char *b) {
  size_t len = strlen(b);
  if (strlen(a) != len) {
    return false;
  }
  uint8_t diff = 0;
  for (size_t i = 0; i < len; ++i) {
    diff |= (uint8_t)(a[i] ^ b[i]);
  }
  return diff == 0;
}

// Checks an "Authorization: Basic base64(user:password)" header. Any user name
// will do.
static bool login_valid(httpd_req_t *req, const char *pass, bool *given) {
  static const char scheme[] = "Basic ";
  char header[192];
  unsigned char login[144];
  size_t len = 0;
  *given = false;
  if (httpd_req_get_hdr_value_str(req, "Authorization", header,
                                  sizeof(header)) != ESP_OK ||
      strncasecmp(header, scheme, sizeof(scheme) - 1) != 0) {
    return false;
  }
  *given = true;
  const char *encoded = header + sizeof(scheme) - 1;
  if (mbedtls_base64_decode(login, sizeof(login) - 1, &len,
                            (const unsigned char *)encoded,
                            strlen(encoded)) != 0) {
    return false;
  }
  login[len] = '\0';
  const char *colon = strchr((const char *)login, ':');
  return colon != NULL && password_equal(colon + 1, pass);
}

static bool track_exists(const app_config_t *cfg) {
  return cfg->track_log || track_has_points();
}

// Answers requests that are not allowed. While there is a track log, everyone on
// the user's WiFi has to know the hotspot password. This covers all pages,
// because the settings can change that password. Users of the hotspot know it.
static bool reject_request(httpd_req_t *req) {
  if (reject_foreign_request(req)) {
    return true;
  }
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Busy");
    return true;
  }
  if (s_ap_active || cfg.ap_pass[0] == '\0' || !track_exists(&cfg)) {
    return false;
  }
  bool given;
  if (login_valid(req, cfg.ap_pass, &given)) {
    return false;
  }
  if (given) {
    vTaskDelay(pdMS_TO_TICKS(1000)); // Slows down guessing.
  }
  httpd_resp_set_status(req, "401 Unauthorized");
  httpd_resp_set_hdr(req, "WWW-Authenticate",
                     "Basic realm=\"AlphaLoc\", charset=\"UTF-8\"");
  httpd_resp_sendstr(req, "Log in with the hotspot password and any user name.");
  return true;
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

// Writes the last known position. Same colours as AGE on the display.
static void render_position(char *out, size_t out_len) {
  gps_fix_t fix;
  if (!gps_get_latest(&fix) || !fix.valid) {
    snprintf(out, out_len,
             "<span class=\"dot dot-red\"></span><span>Last fix: none</span>");
    return;
  }
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  gps_status_t gps_status;
  bool locked = gps_get_status(&gps_status) && gps_status.has_lock;
  uint32_t age_s =
      (uint32_t)((esp_timer_get_time() - fix.last_fix_time_us) / 1000000);
  bool minutes = age_s >= 120;
  snprintf(out, out_len,
           "<span class=\"dot %s\"></span><span>Last fix: %u %s ago, "
           "<a target=\"_blank\" rel=\"noreferrer\" "
           "href=\"https://www.openstreetmap.org/?mlat=%.5f&amp;mlon=%.5f"
           "&amp;zoom=16\">%.5f, %.5f</a></span>",
           age_s > cfg.max_gps_age_s ? "dot-red"
           : locked                  ? "dot-green"
                                     : "dot-yellow",
           (unsigned)(minutes ? age_s / 60 : age_s), minutes ? "min" : "s",
           fix.lat_deg, fix.lon_deg, fix.lat_deg, fix.lon_deg);
}

static const char *reset_reason_str(void) {
  switch (esp_reset_reason()) {
  case ESP_RST_POWERON:
    // The Feather also reports a press of RESET as power-on.
    return "power-on or reset button";
  case ESP_RST_SW:
    return "software restart";
  case ESP_RST_DEEPSLEEP:
    return "wake from deep sleep";
  case ESP_RST_PANIC:
    return "crash";
  case ESP_RST_TASK_WDT:
    return "task watchdog";
  case ESP_RST_INT_WDT:
    return "interrupt watchdog";
  case ESP_RST_WDT:
    return "watchdog";
  case ESP_RST_BROWNOUT:
    return "brown-out";
  case ESP_RST_USB:
    return "USB reset";
  case ESP_RST_JTAG:
    return "JTAG reset";
  case ESP_RST_EFUSE:
    return "eFuse error";
  case ESP_RST_SDIO:
    return "SDIO reset";
  default:
    return "unknown reset";
  }
}

// Writes one status item for each camera that can be connected.
static void render_cameras(char *out, size_t out_len, unsigned max_cameras) {
  static const struct {
    const char *dot;
    const char *text;
  } k_status[] = {
      [BLE_CAMERA_OFF] = {"dot-red", "disconnected"},
      [BLE_CAMERA_PAIR] = {"dot-blue", "connected, not bonded"},
      [BLE_CAMERA_WAIT] = {"dot-yellow",
                           "connected, bonded, location not accepted"},
      [BLE_CAMERA_IDLE] = {"dot-cyan",
                           "connected, bonded, no location sent recently"},
      [BLE_CAMERA_OK] = {"dot-green", "connected, bonded, receiving locations"},
  };
  size_t used = 0;
  out[0] = '\0';
  for (unsigned i = 0; i < max_cameras && used < out_len; ++i) {
    ble_camera_status_t status = ble_client_camera_status(i);
    char number[8] = "";
    if (max_cameras > 1) {
      snprintf(number, sizeof(number), " %u", (i + 1) % 10);
    }
    int n = snprintf(out + used, out_len - used,
                     "<div class=\"statusitem\"><span class=\"dot %s\"></span>"
                     "<span>Camera%s: %s</span></div>",
                     k_status[status].dot, number, k_status[status].text);
    if (n < 0) {
      return;
    }
    used += (size_t)n;
  }
}

// Writes the status items, which the page also reloads by itself.
static bool render_status(char *out, size_t out_len) {
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  gps_status_t gps_status = {0};
  char gps_const_str[32] = "n/a";
  if (gps_get_status(&gps_status)) {
    constellation_to_str(gps_status.constellations, gps_const_str,
                         sizeof(gps_const_str));
  }
  char cameras[160 * CAMERAS_MAX];
  render_cameras(cameras, sizeof(cameras), cfg.max_cameras);
  // Without a lock, the last position is still sent until it is too old.
  bool held = false;
  gps_fix_t fix;
  if (!gps_status.has_lock && gps_get_latest(&fix)) {
    held = gps_fix_usable(&fix, esp_timer_get_time(), cfg.max_gps_age_s);
  }
  const char *gps_dot_class = gps_status.has_lock
                                  ? (gps_status.weak_fix ? "dot-yellow"
                                                         : "dot-green")
                              : held ? "dot-yellow"
                                     : "dot-red";
  const char *gps_lock_str;
  char satellites[64];
  if (gps_status.has_lock) {
    gps_lock_str = gps_status.weak_fix ? "weak fix" : "lock";
    snprintf(satellites, sizeof(satellites), "%u sats, %s",
             (unsigned)gps_status.satellites, gps_const_str);
  } else if (gps_status.no_data) {
    gps_lock_str = "no data from GPS module";
    snprintf(satellites, sizeof(satellites), "check wiring and baud rate");
  } else {
    gps_lock_str = held ? "no lock, holding last position" : "no lock";
    snprintf(satellites, sizeof(satellites), "%u satellites visible, %u strong",
             (unsigned)gps_status.visible, (unsigned)gps_status.strong);
  }
  char battery[160] = "";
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
  } else if (bat.usb_power) {
    snprintf(bat_text, sizeof(bat_text), "Battery: on USB power");
  }
  snprintf(battery, sizeof(battery),
           "<div class=\"statusitem\"><span class=\"dot %s\"></span>"
           "<span>%s</span></div>", bat_dot_class, bat_text);
#endif
  char position[384];
  render_position(position, sizeof(position));
  unsigned uptime_s = (unsigned)(esp_timer_get_time() / 1000000);
  int written = snprintf(
      out, out_len,
      "<div class=\"statusitem\"><span class=\"dot %s\"></span>"
      "<span>GPS: %s, %s</span></div>"
      "<div class=\"statusitem\">%s</div>%s%s"
      "<div class=\"statusitem\">Uptime %uh %02um %02us · %s</div>",
      gps_dot_class, gps_lock_str, satellites, position, cameras, battery,
      uptime_s / 3600, uptime_s / 60 % 60, uptime_s % 60, reset_reason_str());
  return written >= 0 && (size_t)written < out_len;
}

static void note_request(void) {
  atomic_store(&s_last_request_s, (uint32_t)(esp_timer_get_time() / 1000000));
}

static esp_err_t handle_status(httpd_req_t *req) {
  if (body_unexpected(req, 0)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
  }
  note_request();
  char status[STATUS_LEN];
  if (!render_status(status, sizeof(status))) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Status too large");
  }
  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_sendstr(req, status);
}

// The style and script are part of the page's format string, so '%' is doubled.
// The colours are the page and device themes of the design system.
#define PAGE_STYLE                                                             \
  "<style>:root{color-scheme:light dark;--ground:#fff;--surface:#f6f8fb;"      \
  "--line:#ddd;--ink:#16181b;--muted:#5a6068;--fix:#d0201a;--good:#2e9a44;"    \
  "--weak:#f0b429;--off:#d9534f;--pairing:#2f6fdb;--idle:#1aa3b8}"             \
  "@media(prefers-color-scheme:dark){:root{--ground:#17181b;"                  \
  "--surface:#25272b;--line:#3d4046;--ink:#f5f4f0;--muted:#a4a8ae;"            \
  "--fix:#ff3b30;--good:#3ddc5b;--weak:#ffb400;--off:#ff5a52;"                 \
  "--pairing:#5b93ff;--idle:#3dd6e0}}"                                        \
  "*{box-sizing:border-box}"                                                   \
  "body{font:16px/1.5 Arial,Helvetica,sans-serif;margin:24px auto;"            \
  "padding:0 16px;max-width:560px;background:var(--ground);color:var(--ink)}"  \
  "h2{margin:0 0 16px;font-size:20px;font-weight:400;color:var(--muted)}"      \
  "h2 svg{margin:0 12px -9px 0}" /* Lines up the logo and the text. */         \
  "a{color:inherit}h2 path{stroke:var(--ink)}h2 circle{fill:var(--fix)}"       \
  ".panel{margin:0 0 16px;padding:8px 12px;border:1px solid var(--line);"      \
  "border-radius:8px;background:var(--surface)}"                               \
  "form.panel{display:flex;align-items:center;gap:12px}"                       \
  "form+form.panel{margin-top:24px}"                                           \
  "#status{display:flex;flex-wrap:wrap;gap:4px 16px;font-size:14px}"           \
  ".statusitem{display:flex;align-items:center;gap:8px}"                       \
  ".dot{flex:none;width:10px;height:10px;border-radius:50%%}"                  \
  ".dot-green{background:var(--good)}.dot-red{background:var(--off)}"          \
  ".dot-blue{background:var(--pairing)}.dot-yellow{background:var(--weak)}"    \
  ".dot-cyan{background:var(--idle)}"                                          \
  ".dot-gray{background:#9aa3af}"                                              \
  "fieldset{margin:0 0 24px;padding:0;border:0;min-width:0}"                   \
  "fieldset fieldset{margin:0}legend{padding:0;font-weight:600}"               \
  "label{display:block;margin:12px 0 0}"                                       \
  "small{display:block;margin-top:4px;font-size:14px;color:var(--muted)}"      \
  "input,select,button{font:inherit;color:inherit;background:var(--ground);"   \
  "border:1px solid var(--muted);border-radius:4px;padding:8px}"               \
  "input,select{display:block;width:100%%;margin-top:4px}"                     \
  "input[type=checkbox]{display:inline;width:auto;margin:0 8px 0 0}"           \
  "input:disabled{opacity:.5}"                                                 \
  ":focus-visible{outline:2px solid var(--ink);outline-offset:1px}"            \
  "button{padding:8px 16px;cursor:pointer}"                                    \
  ".save{width:100%%;background:var(--fix);border-color:var(--fix);"           \
  "color:var(--ground);font-weight:600}"                                       \
  "footer{text-align:center;overflow-wrap:anywhere}</style>"

// Shows the manual offsets only when they are used, reloads the status and
// restarts the device without leaving the page. The form works without it.
#define PAGE_SCRIPT                                                            \
  "<script>"                                                                   \
  "const d=document,f=d.forms.settings,r=d.forms.restart,"                     \
  "m=d.getElementById('manual'),s=d.getElementById('status');"                 \
  "let restarted=false;"                                                       \
  "onpageshow=f.tz_rule.onchange=()=>{"                                        \
  "m.hidden=m.disabled=f.tz_rule.value!=''};"                                  \
  "async function poll(){if(!d.hidden){"                                       \
  "const c=new AbortController(),t=setTimeout(()=>c.abort(),5000);"            \
  "try{const a=await fetch('/status',{signal:c.signal});"                      \
  "if(!a.ok)throw 0;const h=await a.text();"                                   \
  "if(restarted)location.replace('/');"                                        \
  "if(!s.matches(':active'))s.innerHTML=h}" /* Keep a link being tapped. */    \
  "catch(e){s.textContent='No connection. Settings are only available for a "  \
  "while after power-on or a long button press.'}"                             \
  "clearTimeout(t)}setTimeout(poll,3000)}"                                     \
  "setTimeout(poll,3000);"                                                     \
  "if(r)r.onsubmit=async e=>{e.preventDefault();"                              \
  "try{const a=await fetch('/restart',{method:'POST'});if(!a.ok)throw 0;"      \
  "r.textContent='Restarting. This page reloads when AlphaLoc is back on "     \
  "this network.';setTimeout(()=>restarted=true,2000)}"                        \
  "catch(e){r.append(' Restart failed.')}}"                                    \
  "</script>"

static esp_err_t handle_root(httpd_req_t *req) {
  if (body_unexpected(req, 0)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
  }
  note_request();
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  const size_t page_len = 15360;
  char *page = malloc(page_len);
  if (!page) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "No memory");
  }
  char status[STATUS_LEN];
  if (!render_status(status, sizeof(status))) {
    free(page);
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Status too large");
  }
  // handle_save() redirects to "/?saved".
  char query[8];
  bool saved =
      httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
      strcmp(query, "saved") == 0;
  char camera_name[CONFIG_STR_MAX_64 * 6];
  char camera_mac[MAC_PREFIX_LIST_LEN * 6];
  char wifi_ssid[CONFIG_SSID_MAX_BYTES * 6 + 1];
  char ap_ssid[CONFIG_SSID_MAX_BYTES * 6 + 1];
  const esp_app_desc_t *app = esp_app_get_description();
  char version[sizeof(app->version) * 6];
  html_escape_attr(version, sizeof(version), app->version);
  html_escape_attr(camera_name, sizeof(camera_name), cfg.camera_name_prefix);
  html_escape_attr(camera_mac, sizeof(camera_mac), cfg.camera_mac_prefix);
  html_escape_attr(wifi_ssid, sizeof(wifi_ssid), cfg.wifi_ssid);
  html_escape_attr(ap_ssid, sizeof(ap_ssid), cfg.ap_ssid);
  const char *wifi_pass_hint = cfg.wifi_pass[0] ? "Unchanged" : "None";
  const char *ap_pass_hint = cfg.ap_pass[0] ? "Unchanged" : "None";
  int bonds = 0;
  int bonds_max = 0;
  ble_client_get_bond_count(&bonds, &bonds_max);
  char bonds_text[96];
  snprintf(bonds_text, sizeof(bonds_text), "Paired cameras: %d of %d.%s", bonds,
           bonds_max,
           bonds >= bonds_max ? " Full: forget them to pair a new camera." : "");
  char display_field[320] = "";
#if ALPHALOC_DISPLAY
  snprintf(display_field, sizeof(display_field),
           "<label>Display timeout (0–%u s)"
           "<input name=\"disp_off_s\" aria-describedby=\"display-hint\" "
           "type=\"number\" inputmode=\"numeric\" min=\"0\" max=\"%u\" "
           "required value=\"%u\"></label>"
           "<small id=\"display-hint\">The timer resets when the status "
           "changes. Set to 0 to keep the display on.</small>",
           DISPLAY_OFF_MAX_S, DISPLAY_OFF_MAX_S, (unsigned)cfg.display_off_s);
#endif
  char track_field[640] = "";
  if (track_available()) {
    snprintf(track_field, sizeof(track_field),
             "<fieldset><legend>Track log</legend>"
             "<label>Record positions<select name=\"track_log\" "
             "aria-describedby=\"track-hint\">"
             "<option value=\"0\">Off</option>"
             "<option value=\"1\"%s>On</option></select></label>"
             "<label>Delete positions after (days, 1 to %u)"
             "<input name=\"track_days\" type=\"number\" "
             "inputmode=\"numeric\" min=\"1\" max=\"%u\" required "
             "value=\"%u\"></label>"
             "<small id=\"track-hint\">With a track log, this page asks for "
             "the hotspot password when opened over your WiFi. Any user name "
             "works.</small></fieldset>",
             cfg.track_log ? " selected" : "", TRACK_DAYS_MAX, TRACK_DAYS_MAX,
             (unsigned)cfg.track_days);
  }
  const char *track_panel =
      track_has_points()
          ? "<form class=\"panel\" method=\"POST\" action=\"/track/delete\" "
            "onsubmit=\"return confirm('Delete all recorded positions?')\">"
            "<a href=\"/track.gpx\" download>Download track (GPX)</a> "
            "<button>Delete track</button></form>"
          : "";
  char scan_options[56 * BLE_SCAN_MODE_COUNT];
  size_t used = 0;
  for (size_t i = 0; i < BLE_SCAN_MODE_COUNT; ++i) {
    unsigned pct = k_scan_modes[i].percent;
    int n = snprintf(scan_options + used, sizeof(scan_options) - used,
                     "<option value=\"%u\"%s>%u%%%s</option>", pct,
                     pct == cfg.scan_pct ? " selected" : "", pct,
                     pct == BLE_SCAN_DEFAULT_PCT ? " (default)" : "");
    if (n < 0 || (size_t)n >= sizeof(scan_options) - used) {
      free(page);
      return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                 "Scan options too large");
    }
    used += (size_t)n;
  }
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
      "<title>AlphaLoc Config</title>" WEB_ICON PAGE_STYLE
      "</head><body><h2>" WEB_LOGO "Config</h2>"
      "%s"
      "<div class=\"panel\" id=\"status\">%s</div>"
      "<form name=\"settings\" method=\"POST\" action=\"/save\">"
      "<fieldset><legend>Camera</legend>"
      "<label>Name prefixes<input name=\"cam_name\" maxlength=\"%d\" "
      "aria-describedby=\"name-hint\" "
      "autocapitalize=\"off\" spellcheck=\"false\" value=\"%s\"></label>"
      "<small id=\"name-hint\">Separate several with commas, such as "
      "ILCE-7, ZV-E1. Only applies when pairing new cameras.</small>"
      "<label>MAC prefixes<input name=\"cam_mac\" maxlength=\"%d\" "
      "aria-describedby=\"mac-hint\" "
      "autocapitalize=\"off\" spellcheck=\"false\" value=\"%s\"></label>"
      "<small id=\"mac-hint\">Separate several with commas. Applies to all "
      "cameras, including already paired ones.</small>"
      "</fieldset>"
      "<fieldset><legend>Time</legend>"
      "<label>Time zone (daylight saving is automatic)"
      "<select name=\"tz_rule\">%s</select></label>"
      "<fieldset id=\"manual\">"
      "<label>Manual TZ offset (minutes)<input name=\"tz\" type=\"number\" "
      "min=\"-1440\" max=\"1440\" required value=\"%d\"></label>"
      "<label>Manual DST offset (minutes)<input name=\"dst\" type=\"number\" "
      "min=\"-1440\" max=\"1440\" required value=\"%d\"></label>"
      "</fieldset></fieldset>"
      "<fieldset><legend>WiFi</legend>"
      "<label>Network name<input name=\"wifi_ssid\" maxlength=\"%d\" "
      "autocapitalize=\"off\" spellcheck=\"false\" value=\"%s\"></label>"
      "<label>New network password<input name=\"wifi_pass\" maxlength=\"%d\" "
      "autocapitalize=\"off\" spellcheck=\"false\" autocomplete=\"off\" "
      "placeholder=\"%s\"></label>"
      "<label><input type=\"checkbox\" name=\"wifi_pass_clear\" value=\"1\" "
      "onchange=\"wifi_pass.disabled=checked\">"
      "No network password (open network)</label>"
      "<label>Hotspot name<input name=\"ap_ssid\" maxlength=\"%d\" "
      "autocapitalize=\"off\" spellcheck=\"false\" value=\"%s\"></label>"
      "<label>New hotspot password (at least 8 characters)"
      "<input name=\"ap_pass\" minlength=\"8\" maxlength=\"%d\" "
      "autocapitalize=\"off\" spellcheck=\"false\" autocomplete=\"off\" "
      "placeholder=\"%s\"></label>"
      "<label><input type=\"checkbox\" name=\"ap_pass_clear\" value=\"1\" "
      "onchange=\"ap_pass.disabled=checked\">"
      "No hotspot password (anyone nearby can join)</label>"
      "</fieldset>"
      "%s"
      "<fieldset><legend>Advanced</legend>"
      "<label>Cameras connected at the same time"
      "<select name=\"cam_max\" aria-describedby=\"cam-max-hint\">"
      "<option value=\"1\">1 (default)</option>"
      "<option value=\"2\"%s>2</option></select></label>"
      "<small id=\"cam-max-hint\">With 2, AlphaLoc keeps searching at a low "
      "rate while only one of several paired cameras is connected. This uses "
      "more power.</small>"
      "<label>Bluetooth scan duty cycle"
      "<select name=\"scan_pct\" aria-describedby=\"scan-hint\">"
      "%s</select></label>"
      "<small id=\"scan-hint\">Higher values help find the camera faster "
      "but use more power while searching.</small>"
      "<label>Max GPS age (%u–%u s)<input name=\"max_age_s\" "
      "aria-describedby=\"age-hint\" "
      "type=\"number\" inputmode=\"numeric\" min=\"%u\" max=\"%u\" required "
      "value=\"%u\"></label>"
      "<small id=\"age-hint\">How long to keep sending the last known "
      "position after losing GPS reception.</small>"
      "<label>Send interval (%u–%u s)<input name=\"interval_s\" "
      "aria-describedby=\"interval-hint\" "
      "type=\"number\" inputmode=\"numeric\" min=\"%u\" max=\"%u\" required "
      "value=\"%u\"></label>"
      "<small id=\"interval-hint\">A location is also sent when the camera "
      "connects or focuses.</small>"
      "<label>Config window (%u–%u s)"
      "<input name=\"cfg_win_s\" aria-describedby=\"window-hint\" "
      "type=\"number\" inputmode=\"numeric\" "
      "min=\"%u\" max=\"%u\" required value=\"%u\"></label>"
      "<small id=\"window-hint\">Time for WiFi setup and pairing after "
      "power-on or a long button press. Longer windows use more power.</small>"
      "%s"
      "</fieldset>"
      "<button class=\"save\">Save</button></form>"
      "<form class=\"panel\" method=\"POST\" action=\"/forget\" "
      "onsubmit=\"return confirm('Forget all paired cameras? Each camera must "
      "then be paired again.')\">%s <button>Forget all</button></form>"
      "%s"
      "<footer><small>Firmware version %s</small></footer>"
      PAGE_SCRIPT "</body></html>",
      saved ? "<form class=\"panel\" name=\"restart\" method=\"POST\" "
              "action=\"/restart\">Saved. WiFi and config window changes apply "
              "after a restart. <button>Restart</button></form>"
            : "",
      status, CONFIG_STR_MAX_64 - 1, camera_name, MAC_PREFIX_LIST_LEN - 1,
      camera_mac, zone_options, (int)cfg.tz_offset_min, (int)cfg.dst_offset_min,
      CONFIG_SSID_MAX_BYTES, wifi_ssid, CONFIG_STR_MAX_64 - 1, wifi_pass_hint,
      CONFIG_SSID_MAX_BYTES, ap_ssid, CONFIG_STR_MAX_64 - 1, ap_pass_hint,
      track_field, cfg.max_cameras > 1 ? " selected" : "", scan_options,
      MAX_GPS_AGE_MIN_S, MAX_GPS_AGE_MAX_S,
      MAX_GPS_AGE_MIN_S, MAX_GPS_AGE_MAX_S, (unsigned)cfg.max_gps_age_s,
      GPS_INTERVAL_MIN_MS / 1000, GPS_INTERVAL_MAX_MS / 1000,
      GPS_INTERVAL_MIN_MS / 1000, GPS_INTERVAL_MAX_MS / 1000,
      (unsigned)(cfg.gps_interval_ms / 1000), CONFIG_WINDOW_MIN_S,
      CONFIG_WINDOW_MAX_S, CONFIG_WINDOW_MIN_S, CONFIG_WINDOW_MAX_S,
      (unsigned)cfg.config_window_s, display_field, bonds_text, track_panel,
      version);
  free(zone_options);
  if (written < 0 || (size_t)written >= page_len) {
    free(page);
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Page too large");
  }

  httpd_resp_set_type(req, "text/html");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
  esp_err_t res = httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
  free(page);
  return res;
}

static esp_err_t handle_save(httpd_req_t *req) {
  // Maximum-length strings and normal numeric fields fit when percent-encoded.
  char body[1408];
  if (body_unexpected(req, sizeof(body) - 1)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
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
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Busy");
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
    if (!mac_prefix_list_normalize(next.camera_mac_prefix)) {
      return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                 "Invalid camera MAC prefix field");
    }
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
                               "Invalid network name. Use up to 32 bytes.");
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
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid hotspot name. Use up to 32 bytes.");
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

  result = form_get(body, "scan_pct", value, sizeof("100"));
  uint32_t scan_pct = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       (!parse_u32_range(value, 1, 100, &scan_pct) ||
        !ble_scan_mode(scan_pct)))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid Bluetooth scan duty cycle");
  }
  if (result == FORM_PRESENT) {
    next.scan_pct = (uint8_t)scan_pct;
  }

  result = form_get(body, "cam_max", value, sizeof(value));
  uint32_t max_cameras = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       !parse_u32_range(value, 1, CAMERAS_MAX, &max_cameras))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid number of cameras");
  }
  if (result == FORM_PRESENT) {
    next.max_cameras = (uint8_t)max_cameras;
  }

  result = form_get(body, "max_age_s", value, sizeof(value));
  uint32_t max_age = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       !parse_u32_range(value, MAX_GPS_AGE_MIN_S, MAX_GPS_AGE_MAX_S,
                        &max_age))) {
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

  // Not sent by builds without a display.
  result = form_get(body, "disp_off_s", value, sizeof(value));
  uint32_t display_off = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       !parse_u32_range(value, 0, DISPLAY_OFF_MAX_S, &display_off))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid display off field");
  }
  if (result == FORM_PRESENT) {
    next.display_off_s = display_off;
  }

  // Not sent without a track partition.
  result = form_get(body, "track_log", value, sizeof(value));
  uint32_t track_log = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT && !parse_u32_range(value, 0, 1, &track_log))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid track log field");
  }
  if (result == FORM_PRESENT) {
    next.track_log = track_log != 0;
  }

  result = form_get(body, "track_days", value, sizeof(value));
  uint32_t track_days = 0;
  if (result == FORM_INVALID ||
      (result == FORM_PRESENT &&
       !parse_u32_range(value, 1, TRACK_DAYS_MAX, &track_days))) {
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                               "Invalid track days field");
  }
  if (result == FORM_PRESENT) {
    next.track_days = track_days;
  }

  if (next.ap_pass[0] == '\0' && track_exists(&next)) {
    return httpd_resp_send_err(
        req, HTTPD_400_BAD_REQUEST,
        "The track log needs a hotspot password. To remove the password, switch "
        "the track log off and delete the track first.");
  }

  if (!config_apply(s_cfg, &next)) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Save failed");
  }
  httpd_resp_set_status(req, "303 See Other");
  httpd_resp_set_hdr(req, "Location", "/?saved");
  return httpd_resp_sendstr(req, "Saved.\n");
}

static esp_err_t handle_forget(httpd_req_t *req) {
  if (body_unexpected(req, 0)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
  }
  if (!ble_client_forget_cameras()) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Forgetting cameras failed");
  }
  httpd_resp_set_status(req, "303 See Other");
  httpd_resp_set_hdr(req, "Location", "/");
  return httpd_resp_sendstr(req, "Forgotten.\n");
}

static esp_err_t handle_track(httpd_req_t *req) {
  if (body_unexpected(req, 0)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
  }
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg) || cfg.ap_pass[0] == '\0') {
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                               "Set a hotspot password first");
  }
  httpd_resp_set_type(req, "application/gpx+xml");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  httpd_resp_set_hdr(req, "Content-Disposition",
                     "attachment; filename=\"alphaloc.gpx\"");
  // On a failure, closing the connection shows that the file is not complete.
  esp_err_t err = httpd_resp_sendstr_chunk(req, TRACK_GPX_START);
  track_cursor_t cursor = {0};
  uint32_t previous_time = 0;
  while (err == ESP_OK) {
    track_point_t points[16];
    char text[sizeof(points) / sizeof(points[0]) * TRACK_GPX_POINT_MAX];
    int count = track_read(&cursor, points, sizeof(points) / sizeof(points[0]));
    if (count < 0) {
      return ESP_FAIL;
    }
    if (count == 0) {
      break;
    }
    size_t len = 0;
    for (int i = 0; i < count; ++i) {
      len += track_gpx_point(text + len, &points[i], previous_time);
      previous_time = points[i].time;
    }
    note_request(); // WiFi stays on until the download is done.
    err = httpd_resp_send_chunk(req, text, (ssize_t)len);
  }
  if (err == ESP_OK) {
    err = httpd_resp_sendstr_chunk(req, TRACK_GPX_END);
  }
  if (err == ESP_OK) {
    err = httpd_resp_send_chunk(req, NULL, 0);
  }
  return err;
}

static esp_err_t handle_track_delete(httpd_req_t *req) {
  if (body_unexpected(req, 0)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
  }
  if (!track_clear()) {
    return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                               "Deleting the track failed");
  }
  httpd_resp_set_status(req, "303 See Other");
  httpd_resp_set_hdr(req, "Location", "/");
  return httpd_resp_sendstr(req, "Deleted.\n");
}

static esp_err_t handle_restart(httpd_req_t *req) {
  if (body_unexpected(req, 0)) {
    return ESP_FAIL;
  }
  if (reject_request(req)) {
    return ESP_OK;
  }
  httpd_resp_set_type(req, "text/plain");
  esp_err_t err = httpd_resp_sendstr(req, "Restarting.\n");
  if (err == ESP_OK) {
    vTaskDelay(pdMS_TO_TICKS(500)); // Let the answer reach the browser.
    esp_restart();
  }
  return err;
}

void wifi_web_start(app_config_t *cfg) {
  if (s_started) {
    return;
  }
  s_cfg = cfg;

  // WiFi is optional: on failure, log and carry on without it.
  esp_err_t err = esp_netif_init();
  if (err == ESP_OK) {
    err = esp_event_loop_create_default();
  }
  if (err == ESP_OK) {
    s_wifi_handlers_registered = true;
    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                     &wifi_event_handler, NULL);
  }
  if (err == ESP_OK) {
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                     &wifi_event_handler, NULL);
  }
  if (err == ESP_OK) {
    err = esp_event_handler_register(ALPHALOC_WIFI_EVENT, ESP_EVENT_ANY_ID,
                                     &wifi_event_handler, NULL);
  }
  if (err == ESP_OK) {
    s_netif_sta = esp_netif_create_default_wifi_sta();
    s_netif = s_netif_sta;
    wifi_init_config_t cfg_init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg_init);
  }
  if (err == ESP_OK) {
    // AlphaLoc supplies both passwords on every start. Keep the driver from
    // saving a second copy in flash that can outlive a settings change.
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "WiFi initialization failed: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }

  esp_timer_create_args_t timer_args = {
      .callback = wifi_timer_cb,
      .arg = (void *)WIFI_RECONNECT,
      .dispatch_method = ESP_TIMER_TASK,
      .name = "wifi_reconnect",
      .skip_unhandled_events = true,
  };
  if (esp_timer_create(&timer_args, &s_reconnect_timer) != ESP_OK) {
    ESP_LOGW(TAG, "Failed to create WiFi reconnect timer");
  }
  timer_args.arg = (void *)WIFI_FALLBACK;
  timer_args.name = "wifi_fallback";
  if (esp_timer_create(&timer_args, &s_fallback_timer) != ESP_OK) {
    ESP_LOGW(TAG, "Failed to create WiFi fallback timer");
  }

  app_config_t cfg_snapshot;
  if (!config_get_snapshot(s_cfg, &cfg_snapshot)) {
    cfg_snapshot = *s_cfg;
    config_validate(&cfg_snapshot);
  }
  wifi_config_t wifi_cfg = {0};
  memcpy(wifi_cfg.sta.ssid, cfg_snapshot.wifi_ssid,
         strnlen(cfg_snapshot.wifi_ssid, sizeof(wifi_cfg.sta.ssid)));
  strncpy((char *)wifi_cfg.sta.password, cfg_snapshot.wifi_pass,
          sizeof(wifi_cfg.sta.password) - 1);
  if (cfg_snapshot.wifi_ssid[0] == '\0') {
    // No network to join: offer the hotspot right away.
    if (!start_softap()) {
      wifi_cleanup_resources();
      return;
    }
  } else {
    err = esp_wifi_set_mode(WIFI_MODE_STA);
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
  if (!s_ap_active) {
    start_fallback_deadline();
    err = esp_wifi_connect();
    if (err != ESP_OK) {
      ESP_LOGW(TAG, "WiFi connect start failed: %s", esp_err_to_name(err));
    }
  }

  httpd_config_t server_cfg = HTTPD_DEFAULT_CONFIG();
  server_cfg.uri_match_fn = httpd_uri_match_wildcard;
  // handle_root() needs about 8 KB, most of it for the parts of the page.
  server_cfg.stack_size = 10240;
  // Idle connections must not keep others out.
  server_cfg.lru_purge_enable = true;
  err = httpd_start(&s_server, &server_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "HTTP server start failed: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }

  static const httpd_uri_t k_routes[] = {
      {.uri = "/", .method = HTTP_GET, .handler = handle_root},
      {.uri = "/status", .method = HTTP_GET, .handler = handle_status},
      {.uri = "/save", .method = HTTP_POST, .handler = handle_save},
      {.uri = "/restart", .method = HTTP_POST, .handler = handle_restart},
      {.uri = "/forget", .method = HTTP_POST, .handler = handle_forget},
      {.uri = "/track.gpx", .method = HTTP_GET, .handler = handle_track},
      {.uri = "/track/delete",
       .method = HTTP_POST,
       .handler = handle_track_delete},
  };
  for (size_t i = 0; err == ESP_OK && i < sizeof(k_routes) / sizeof(k_routes[0]);
       ++i) {
    err = httpd_register_uri_handler(s_server, &k_routes[i]);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "HTTP route registration failed: %s", esp_err_to_name(err));
    wifi_cleanup_resources();
    return;
  }

  s_started = true;
  ESP_LOGI(TAG, "WiFi web started");
  if (config_ap_pass_is_generated(&cfg_snapshot)) {
    // Not a log message: release builds drop those, and without a display this is
    // the only way to learn the password of a new device.
    printf("Hotspot \"%s\" password: %s\n", cfg_snapshot.ap_ssid,
           cfg_snapshot.ap_pass);
  }
}

void wifi_web_stop(void) {
  if (!s_started) {
    return;
  }
  wifi_cleanup_resources();
  ESP_LOGI(TAG, "WiFi web stopped");
}

bool wifi_web_password_needed(const app_config_t *cfg) {
  return s_started && (s_ap_active || track_exists(cfg));
}

bool wifi_web_in_use(void) {
  uint32_t last = atomic_load(&s_last_request_s);
  return last != 0 &&
         (uint32_t)(esp_timer_get_time() / 1000000) - last < IN_USE_TIMEOUT_S;
}

void wifi_web_get_address(char *out, size_t out_len) {
  esp_ip4_addr_t ip = {.addr = atomic_load(&s_address)};
  if (ip.addr == 0) {
    out[0] = '\0';
  } else {
    snprintf(out, out_len, IPSTR, IP2STR(&ip));
  }
}
