#include "ble_client.h"

#include <stdatomic.h>
#include <string.h>

#include "ble_scan.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "location_payload.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "sony_adv.h"
#include "store/config/ble_store_config.h"
#include "timezone.h"

#if MYNEWT_VAL(BLE_RESTART_PAIR)
#error "NimBLE must not pair again by itself, see CMakeLists.txt"
#endif
#if MYNEWT_VAL(BLE_EXT_ADV)
#error "AlphaLoc handles only BLE_GAP_EVENT_DISC. Disable CONFIG_BT_NIMBLE_EXT_ADV"
#endif

// A stalled BLE host or GPS task must trigger a restart.
#if !CONFIG_ESP_TASK_WDT_INIT || !CONFIG_ESP_TASK_WDT_PANIC
#error "AlphaLoc requires CONFIG_ESP_TASK_WDT_INIT and CONFIG_ESP_TASK_WDT_PANIC"
#endif

static const char *TAG = "ble_client";

#ifndef ALPHALOC_VERBOSE
#define ALPHALOC_VERBOSE 0
#endif

#if ALPHALOC_VERBOSE
#define VLOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
#define VLOGW(...) ESP_LOGW(TAG, __VA_ARGS__)
#else
#define VLOGI(...) ((void)0)
#define VLOGW(...) ((void)0)
#endif

#ifndef BLE_ERR_REM_USER_CONN_TERM
#define BLE_ERR_REM_USER_CONN_TERM 0x13
#endif

extern void ble_store_config_init(void);
extern int ble_store_util_delete_peer(const ble_addr_t *addr);

typedef struct {
  uint16_t conn_handle;
  uint16_t loc_svc_start;
  uint16_t loc_svc_end;
  uint16_t rem_svc_start;
  uint16_t rem_svc_end;
  uint16_t chr_dd01;
  uint16_t end_dd01;
  uint16_t cccd_dd01;
  uint16_t chr_dd11;
  uint16_t chr_dd21;
  uint16_t chr_dd30;
  uint16_t chr_dd31;
  uint16_t chr_ff02;
  uint16_t end_ff02;
  uint16_t cccd_ff02;
  bool loc_chrs_complete; // The location characteristics were fully listed.
} ble_handles_t;

typedef enum {
  DISC_NONE = 0,
  DISC_MTU,
  DISC_LOC_SVC,
  DISC_ALL_SVC,
  DISC_LOC_CHR,
  DISC_ALL_CHR,
  DISC_REM_SVC,
  DISC_REM_CHR,
  DISC_REM_DSC,
} disc_state_t;

static ble_handles_t s_handles;
static disc_state_t s_disc_state;
static bool s_discovery_in_progress;
static uint32_t s_discovery_generation;
static bool s_discovery_reconnect_pending;
static bool s_dd21_in_progress;
static struct ble_npl_callout s_setup_retry_callout;
static bool s_setup_retry_initialized;
static uint8_t s_own_addr_type;
static const app_config_t *s_cfg;
static ble_focus_cb_t s_focus_cb;
static void *s_focus_ctx;
static bool s_require_tz_dst;
static int16_t s_tz_off_min;
static int16_t s_dst_off_min;
static bool s_connecting_camera;

// Setup makes many sequential requests. Keep NimBLE's defaults except for
// the interval, then restore the normal range to save camera battery.
static const struct ble_gap_conn_params s_setup_conn_params = {
    .scan_itvl = 0x0010,
    .scan_window = 0x0010,
    .itvl_min = BLE_GAP_CONN_ITVL_MS(15),
    .itvl_max = BLE_GAP_CONN_ITVL_MS(15),
    .latency = BLE_GAP_INITIAL_CONN_LATENCY,
    .supervision_timeout = BLE_GAP_INITIAL_SUPERVISION_TIMEOUT,
    .min_ce_len = BLE_GAP_INITIAL_CONN_MIN_CE_LEN,
    .max_ce_len = BLE_GAP_INITIAL_CONN_MAX_CE_LEN,
};
static bool s_using_setup_interval;

// Restart a scan that failed to start or a connection attempt NimBLE dropped
// without an event. A link being set up is resolved by the controller within
// 40 s, so a longer idle time means the attempt is gone.
#define SCAN_CHECK_INTERVAL_MS 10000
#define CONNECT_IDLE_CHECKS_MAX 6
static struct ble_npl_callout s_scan_check_callout;
static bool s_scan_check_initialized;
static uint8_t s_connect_idle_checks;

// Scanning for other cameras stops for the duration of each attempt.
#define CAMERA_CONNECT_TIMEOUT_MS 10000
// NimBLE can repeat a connection attempt three times. A disconnect
// normally completes within the link supervision timeout (at most 32 s).
#define CONNECT_STUCK_US (180LL * 1000000LL)
#define DISCONNECT_STUCK_US (60LL * 1000000LL)
#define SCAN_FAILED_CHECKS_MAX 6
static int64_t s_connect_active_since_us;
static int64_t s_disconnect_deadline_us;
static uint8_t s_scan_failed_checks;
static bool s_restart_wanted;

// Well below the 5 s of the task watchdog.
#define WATCHDOG_INTERVAL_MS 1000
static struct ble_npl_callout s_watchdog_callout;
static esp_task_wdt_user_handle_t s_watchdog_user;

// A controller that never answers must not keep rebooting GPS and track logging.
#define HOST_UNSYNCED_MAX_US (30LL * 1000000LL)
#define HOST_RESTARTS_MAX 3
#define HOST_RESTARTS_MAGIC 0xB1E50000u
static int64_t s_unsynced_since_us;
// Retained across watchdog resets. The upper bits identify a valid count.
static RTC_NOINIT_ATTR uint32_t s_host_restarts;

// Each scan round clears the controller's duplicate filter, so devices that
// were passed over are reported again and judged anew. Short, to notice soon
// when the pairing menu of a camera is opened.
#define SCAN_ROUND_MS 3000
#define SCAN_STUCK_US (30LL * 1000000LL)
static int64_t s_scan_round_started_us;

// Paired cameras get this head start before an unpaired one is tried.
#define PAIRED_HEAD_START_US (10LL * 1000000LL)
static int64_t s_search_started_us;

// A camera may report a service change on every connection. Give discovery
// a chance to finish even if the reports keep coming.
#define SERVICE_CHANGE_RECONNECTS_MAX 2
#define SEEN_DEVICES_MAX 16
typedef struct {
  ble_addr_t addr;
  int64_t last_seen_us; // 0 marks a free entry.
  int64_t ignore_until_us;
  bool is_camera;
  bool pairing_closed; // Its pairing menu is not open.
  bool retried_link_loss; // One immediate retry until encryption succeeds.
  bool mtu_unanswered; // It never answered the MTU request, so stop asking.
  bool default_conn_params; // A previous attempt failed during fast setup.
  uint8_t service_changes; // Reconnects since the last accepted location.
  char name[CONFIG_STR_MAX_32];
} seen_device_t;
static seen_device_t s_seen_devices[SEEN_DEVICES_MAX];
static ble_addr_t s_camera_addr;
static uint8_t s_dd21_retry;
static bool s_location_enabled;
static bool s_loc_enable_in_flight;
static uint32_t s_loc_enable_generation;
static bool s_dd21_ready;
static bool s_dd21_pending;
static bool s_encrypted;
static bool s_notify_pending;
static bool s_remote_disc_started;
static bool s_dsc_pending_ff02;
static bool s_dsc_in_progress;
static int64_t s_last_loc_enable_attempt_us;

// Reported camera answers to location requests: location linking is off in the
// camera menu, or another device holds the location lock.
#define ATT_ERR_LOCATION_LINK_OFF 0x9D
#define ATT_ERR_LOCATION_LOCKED 0x9F
#define LOCATION_RETRY_US (3LL * 1000000LL)
// While refused, stay connected and ask again at this interval.
#define LOCATION_REFUSED_RETRY_US (10LL * 1000000LL)
#define LOCATION_WRITE_FAILURES_MAX 3
#define LOCATION_START_FAILURES_MAX 3
// Each optional subscription step retries only after another accepted location.
#define SUBSCRIBE_ATTEMPTS_MAX 3
static struct {
  uint8_t write_failures; // In a row, at most LOCATION_WRITE_FAILURES_MAX.
  uint8_t start_failures; // Consecutive local failures before a write starts.
  bool refused;
  // Location was suspended after rejected writes and no write has been
  // accepted since. A camera that keeps rejecting them is reconnected.
  bool writes_rejected;
  bool write_started; // Since location was last enabled.
  bool dd01_started;
  uint8_t dd01_attempts;
  uint8_t remote_attempts;
  uint8_t ff02_attempts;
} s_location_state;
// Host task only. Long writes share the camera's prepare queue, so only one
// location can be outstanding, even across a change of linking state.
static bool s_loc_write_in_flight;
static uint32_t s_loc_write_generation;
static int64_t s_last_dd21_attempt_us;
static int64_t s_last_security_attempt_us;
static int64_t s_last_disc_attempt_us;
// An unanswered MTU request blocks every later request on the same link.
#define MTU_ANSWER_TIMEOUT_US (5LL * 1000000LL)
// Disconnect and rescan if a camera link stays incomplete this long.
#define CAMERA_SETUP_TIMEOUT_US (60LL * 1000000LL)
static int64_t s_setup_deadline_us;
typedef enum {
  DSC_NONE = 0,
  DSC_FF02,
} dsc_target_t;
static dsc_target_t s_dsc_target;
static uint8_t s_dsc_retry_count;
static struct ble_npl_callout s_dsc_retry_callout;
static bool s_dsc_retry_initialized;
static int8_t s_last_chr_interest;
static bool s_ff02_cccd_deferred;
static bool s_ff02_cccd_sent;
#if ALPHALOC_VERBOSE
static bool s_payload_logged;
#endif
static atomic_bool s_pairing_window;
static bool s_bonded_camera;
static bool s_rebond_attempted;
static bool s_retried_disc_after_enc;

// The status/mailbox and focus callback pair are protected by this lock.
// Camera/GATT state belongs to the NimBLE host task after initialization.
static portMUX_TYPE s_client_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
  bool active;
  bool connected;
  bool bonded;
  bool ready;
  bool accepting;
  bool pending;
  bool wakeup_pending;
  int64_t last_accept_us; // Last write the camera accepted, 0 for none.
  int64_t accept_window_us; // How long an accepted write counts as recent.
  int bond_count;
  gps_fix_t fix;
} s_client;
static struct ble_npl_callout s_location_callout;
static bool s_location_callout_initialized;
static struct ble_npl_callout s_forget_callout;
static bool s_forget_callout_initialized;
static atomic_bool s_forget_pending;

// A location counts as delivered for two send intervals, at least 10 s, plus a
// margin for the write itself.
#define ACCEPT_WINDOW_MIN_US (10LL * 1000000LL)
#define ACCEPT_WINDOW_MARGIN_US (2LL * 1000000LL)

static bool client_active(void) {
  portENTER_CRITICAL(&s_client_lock);
  bool active = s_client.active;
  portEXIT_CRITICAL(&s_client_lock);
  return active;
}

// Host-only: invalidate pending data whenever the connection or setup changes.
// Clearing the copied fix also handles reused connection/attribute handles.
static void publish_camera_status(bool invalidate_location) {
  portENTER_CRITICAL(&s_client_lock);
  s_client.connected = s_client.active &&
                       s_handles.conn_handle != BLE_HS_CONN_HANDLE_NONE;
  s_client.bonded = s_client.connected && s_bonded_camera;
  s_client.ready = s_client.connected && s_location_callout_initialized &&
                   s_encrypted && s_location_enabled &&
                   !s_discovery_reconnect_pending && s_handles.chr_dd11 != 0 &&
                   (s_handles.chr_dd21 == 0 || s_dd21_ready);
  s_client.accepting =
      s_client.ready &&
      s_location_state.write_failures < LOCATION_WRITE_FAILURES_MAX;
  if (!s_client.ready) {
    s_client.last_accept_us = 0;
  }
  if (invalidate_location) {
    s_client.pending = false;
  }
  portEXIT_CRITICAL(&s_client_lock);
}

static void ble_start_scan(void);
static void start_scan_round(void);
static void schedule_dsc_retry(void);
static void try_start_ff02_dsc(uint16_t conn_handle);
static void try_start_pending_dsc(uint16_t conn_handle);
static void enable_location_updates(uint16_t conn_handle);
static void subscribe_ff02(void);
static void retry_camera_setup(void);
static void schedule_camera_setup_retry(void);
static void reset_camera_setup_state(void);
static void camera_link_closed(void);
static bool enc_failure_needs_rebond(int status);
static int dd21_read_cb(uint16_t conn_handle,
                        const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg);
static int cccd_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg);
#if ALPHALOC_VERBOSE
static int cccd_read_cb(uint16_t conn_handle,
                        const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg);
#endif
typedef struct {
  const char *label;
  uint16_t handle;
  uint16_t chr_handle;
} cccd_ctx_t;

static cccd_ctx_t s_cccd_ff02_ctx = {"FF02", 0, 0};
// Host task only. Also updates the count that ble_client_get_bond_count()
// reports. Keep the last good count on error.
static int load_bonded_peers(ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)]) {
  int num = 0;
  int rc = ble_store_util_bonded_peers(peers, &num,
                                       MYNEWT_VAL(BLE_STORE_MAX_BONDS));
  if (rc != 0) {
    ESP_LOGW(TAG, "Bond list unavailable: %d", rc);
    return -1;
  }
  portENTER_CRITICAL(&s_client_lock);
  s_client.bond_count = num;
  portEXIT_CRITICAL(&s_client_lock);
  return num;
}

static void refresh_bond_count(void) {
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  load_bonded_peers(peers);
}

// An interrupted restore can also leave a peer key without our own record.
static int first_peer_key(struct ble_store_value_sec *value) {
  struct ble_store_key_sec key = {.peer_addr = *BLE_ADDR_ANY};
  int rc = ble_store_read_peer_sec(&key, value);
  if (rc != 0 && rc != BLE_HS_ENOENT) {
    ESP_LOGW(TAG, "Peer key list unavailable: %d", rc);
  }
  return rc;
}

static bool has_bonded_peer(void) {
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  struct ble_store_value_sec value;
  // First pairing outside the window requires both lists to be empty.
  return load_bonded_peers(peers) != 0 ||
         first_peer_key(&value) != BLE_HS_ENOENT;
}

enum peer_bond { BOND_ERROR, BOND_MISSING, BOND_INCOMPLETE, BOND_READY };

// The list contains our own records. NimBLE needs the separately saved peer
// key to encrypt the link. Without it, security initiation starts pairing.
static enum peer_bond peer_bond_status(const ble_addr_t *addr) {
  struct ble_store_key_sec key = {.peer_addr = *addr};
  key.peer_addr.type &= 1; // Resolved identity types 2/3 are stored as 0/1.
  if (ble_addr_cmp(&key.peer_addr, BLE_ADDR_ANY) == 0) {
    return BOND_ERROR;
  }
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int num = load_bonded_peers(peers);
  if (num < 0) {
    return BOND_ERROR;
  }
  struct ble_store_value_sec value;
  int rc = ble_store_read_peer_sec(&key, &value);
  if (rc != 0 && rc != BLE_HS_ENOENT) {
    ESP_LOGW(TAG, "Camera key unavailable: %d", rc);
    return BOND_ERROR;
  }
  for (int i = 0; i < num; ++i) {
    if (ble_addr_cmp(&peers[i], &key.peer_addr) == 0) {
      return rc == 0 && value.ltk_present ? BOND_READY : BOND_INCOMPLETE;
    }
  }
  return rc == 0 ? BOND_INCOMPLETE : BOND_MISSING;
}

static bool peer_is_bonded(const ble_addr_t *addr) {
  return addr && peer_bond_status(addr) == BOND_READY;
}

// NimBLE saves the pairing method with the peer key before reporting encryption.
static void log_bond_kind(const ble_addr_t *peer_id_addr) {
  struct ble_store_key_sec key = {.peer_addr = *peer_id_addr};
  if (ble_addr_cmp(&key.peer_addr, BLE_ADDR_ANY) == 0) {
    return; // A wildcard lookup could report another camera's bond.
  }
  struct ble_store_value_sec bond;
  int rc = ble_store_read_peer_sec(&key, &bond);
  if (rc != 0) {
    ESP_LOGW(TAG, "Cannot read pairing method: %d", rc);
  } else if (bond.ltk_present) {
    ESP_LOGI(TAG, "Bond: %s pairing",
             bond.sc ? "secure connections" : "legacy");
  }
}

// Anyone can pose as a Sony camera, or copy the address of a paired one, and
// would receive the location once paired. So pairing, also again, needs the
// window, unless no device is paired yet.
static bool pairing_allowed(void) {
  return atomic_load(&s_pairing_window) || !has_bonded_peer();
}

static bool addr_equal(const ble_addr_t *a, const ble_addr_t *b) {
  return a && b && a->type == b->type &&
         memcmp(a->val, b->val, sizeof(a->val)) == 0;
}

static bool delete_peer_bond(const ble_addr_t *addr) {
  // In the store the all-zero public address matches every peer.
  if (ble_addr_cmp(addr, BLE_ADDR_ANY) == 0) {
    ESP_LOGW(TAG, "Refusing wildcard bond deletion");
    return false;
  }
  int rc = ble_store_util_delete_peer(addr);
  if (rc != 0) {
    ESP_LOGW(TAG, "Bond delete failed: %d", rc);
  }
  refresh_bond_count();
  return rc == 0;
}

static bool delete_camera_bond(const struct ble_gap_conn_desc *desc) {
  if (ble_addr_cmp(&desc->peer_id_addr, BLE_ADDR_ANY) == 0 ||
      !delete_peer_bond(&desc->peer_ota_addr)) {
    return false;
  }
  return addr_equal(&desc->peer_id_addr, &desc->peer_ota_addr) ||
         delete_peer_bond(&desc->peer_id_addr);
}

static bool enc_failure_needs_rebond(int status) {
  return status == BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_AUTH_FAIL);
}

static void reset_camera_setup_state(void) {
  if (s_dsc_retry_initialized) {
    ble_npl_callout_stop(&s_dsc_retry_callout);
  }
  uint16_t conn_handle = s_handles.conn_handle;
  memset(&s_handles, 0, sizeof(s_handles));
  s_handles.conn_handle = conn_handle;
  s_disc_state = DISC_NONE;
  s_discovery_in_progress = false;
  s_discovery_generation++;
  s_dd21_in_progress = false;
  s_location_enabled = false;
  s_loc_enable_in_flight = false;
  s_loc_enable_generation++;
  s_loc_write_in_flight = false;
  s_dd21_retry = 0;
  s_dd21_ready = false;
  s_dd21_pending = false;
  s_notify_pending = false;
  s_remote_disc_started = false;
  s_dsc_pending_ff02 = false;
  s_dsc_in_progress = false;
  s_dsc_target = DSC_NONE;
  s_dsc_retry_count = 0;
  s_last_chr_interest = 0;
  s_ff02_cccd_deferred = false;
  s_ff02_cccd_sent = false;
  s_retried_disc_after_enc = false;
  memset(&s_location_state, 0, sizeof(s_location_state));
  s_last_disc_attempt_us = 0;
  s_last_dd21_attempt_us = 0;
  s_last_loc_enable_attempt_us = 0;
  publish_camera_status(true);
  schedule_camera_setup_retry();
}

static void addr_to_str(const ble_addr_t *addr, char *out, size_t len) {
  snprintf(out, len, "%02X:%02X:%02X:%02X:%02X:%02X", addr->val[5],
           addr->val[4], addr->val[3], addr->val[2], addr->val[1],
           addr->val[0]);
}

static bool str_prefix_match(const char *value, const char *prefix) {
  if (prefix == NULL || prefix[0] == '\0') {
    return true;
  }
  if (value == NULL) {
    return false;
  }
  size_t prefix_len = strlen(prefix);
  return strncasecmp(value, prefix, prefix_len) == 0;
}

static void log_mfg_data(const uint8_t *data, uint8_t len) {
  if (!ALPHALOC_VERBOSE) {
    return;
  }
  char buf[64];
  size_t pos = 0;
  for (uint8_t i = 0; i < len && pos + 3 < sizeof(buf); ++i) {
    pos += snprintf(buf + pos, sizeof(buf) - pos, "%02X", data[i]);
  }
  buf[pos] = '\0';
  VLOGI("Sony ADV mfg_data len=%u data=%s", (unsigned)len, buf);
}

static void make_sony_uuid(uint16_t first, uint16_t second,
                           ble_uuid128_t *out) {
  uint8_t bytes[16] = {0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       0xFF,
                       (uint8_t)(second & 0xFF),
                       (uint8_t)(second >> 8),
                       (uint8_t)(first & 0xFF),
                       (uint8_t)(first >> 8),
                       0x00,
                       0x80};
  out->u.type = BLE_UUID_TYPE_128;
  memcpy(out->value, bytes, sizeof(bytes));
}

// Returns the entry for this address, replacing the least recently seen device
// when full. Other devices are replaced before cameras.
static seen_device_t *remember_device(const ble_addr_t *addr, int64_t now) {
  seen_device_t *slot = &s_seen_devices[0];
  for (size_t i = 0; i < SEEN_DEVICES_MAX; ++i) {
    seen_device_t *dev = &s_seen_devices[i];
    if (dev->last_seen_us != 0 && addr_equal(&dev->addr, addr)) {
      dev->last_seen_us = now;
      return dev;
    }
    if (dev->is_camera != slot->is_camera
            ? slot->is_camera
            : dev->last_seen_us < slot->last_seen_us) {
      slot = dev;
    }
  }
  memset(slot, 0, sizeof(*slot));
  slot->addr = *addr;
  slot->last_seen_us = now;
  return slot;
}

static bool should_connect_camera(const struct ble_gap_disc_desc *desc,
                                  const struct ble_hs_adv_fields *fields) {
  bool is_camera = sony_adv_is_camera(fields->mfg_data, fields->mfg_data_len);
  bool has_name = fields->name != NULL && fields->name_len > 0;
  if (!is_camera && !has_name) {
    return false;
  }
  // The name and the manufacturer data may arrive in separate packets.
  int64_t now = esp_timer_get_time();
  seen_device_t *dev = remember_device(&desc->addr, now);
  if (has_name) {
    size_t len = fields->name_len < sizeof(dev->name) - 1
                     ? fields->name_len
                     : sizeof(dev->name) - 1;
    memcpy(dev->name, fields->name, len);
    dev->name[len] = '\0';
  }
  if (is_camera) {
    dev->is_camera = true;
    dev->pairing_closed =
        sony_adv_pairing_closed(fields->mfg_data, fields->mfg_data_len);
    log_mfg_data(fields->mfg_data, fields->mfg_data_len);
  }
  if (!dev->is_camera) {
    return false;
  }

  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  char addr_str[18];
  addr_to_str(&desc->addr, addr_str, sizeof(addr_str));
  if (!str_prefix_match(addr_str, cfg.camera_mac_prefix)) {
    VLOGI("ADV ignored: mac %s != %s", addr_str, cfg.camera_mac_prefix);
    return false;
  }
  if (now < dev->ignore_until_us) {
    VLOGI("ADV ignored: %s failed recently", addr_str);
    return false;
  }
  enum peer_bond bond = peer_bond_status(&desc->addr);
  if (bond == BOND_ERROR) {
    return false;
  }
  if (bond == BOND_READY) {
    VLOGI("ADV matched paired camera: %s", addr_str);
    return true;
  }
  if (!pairing_allowed()) {
    VLOGI("ADV ignored: %s is not paired, pairing window closed", addr_str);
    return false;
  }
  // peer_bond_status() just refreshed the count. NimBLE needs a free slot
  // to pair, even when the camera has its pairing menu open.
  int count, max;
  ble_client_get_bond_count(&count, &max);
  if (count >= max) {
    VLOGI("ADV ignored: no bond slot free for %s", addr_str);
    return false;
  }
  // It would not answer, and block the link until pairing times out after 30 s.
  if (dev->pairing_closed) {
    VLOGI("ADV ignored: pairing menu of %s is not open", addr_str);
    return false;
  }

  if (cfg.camera_name_prefix[0] != '\0') {
    if (dev->name[0] == '\0') {
      // The name may arrive in another packet.
      VLOGI("ADV deferred: no name yet from %s", addr_str);
      return false;
    }
    if (!str_prefix_match(dev->name, cfg.camera_name_prefix)) {
      VLOGI("ADV ignored: name does not match %s", cfg.camera_name_prefix);
      return false;
    }
  }
  if (now - s_search_started_us < PAIRED_HEAD_START_US && has_bonded_peer()) {
    VLOGI("ADV deferred: looking for a paired camera before %s", addr_str);
    return false;
  }
  VLOGI("ADV matched Sony camera: %s", addr_str);
  return true;
}

// Leaves enough time to try another camera, and is short enough to try this one
// again while the pairing window is open.
#define IGNORE_CAMERA_US (15LL * 1000000LL)

// The entry of the camera that is connected or being connected.
static seen_device_t *current_camera(void) {
  seen_device_t *dev = remember_device(&s_camera_addr, esp_timer_get_time());
  dev->is_camera = true;
  return dev;
}

static void ignore_camera(void) {
  current_camera()->ignore_until_us = esp_timer_get_time() + IGNORE_CAMERA_US;
}

// Keeps a camera that does not pair from blocking the others.
static void ignore_unpaired_camera(const ble_addr_t *peer_id_addr) {
  if (s_bonded_camera || peer_is_bonded(&s_camera_addr) ||
      peer_is_bonded(peer_id_addr)) {
    return;
  }
  ignore_camera();
  ESP_LOGI(TAG, "Camera did not pair; ignoring it for a while");
}

static int gatt_disc_chrs_cb(uint16_t conn_handle,
                             const struct ble_gatt_error *error,
                             const struct ble_gatt_chr *chr, void *arg);
static int gatt_disc_svc_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            const struct ble_gatt_svc *svc, void *arg);
static int gatt_disc_dsc_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            uint16_t chr_val_handle,
                            const struct ble_gatt_dsc *dsc, void *arg);
static int gatt_disc_all_svc_cb(uint16_t conn_handle,
                                const struct ble_gatt_error *error,
                                const struct ble_gatt_svc *svc, void *arg);
static bool uuid_matches(const ble_uuid_any_t *uuid, uint16_t first,
                         uint16_t second);
static bool uuid16_matches(const ble_uuid_any_t *uuid, uint16_t short_uuid);
static void start_all_char_discovery(uint16_t conn_handle);

static bool begin_discovery(uint16_t conn_handle, disc_state_t state) {
  if (!client_active() || conn_handle == BLE_HS_CONN_HANDLE_NONE ||
      conn_handle != s_handles.conn_handle || s_discovery_reconnect_pending ||
      s_discovery_in_progress || s_dsc_in_progress) {
    return false;
  }
  s_discovery_generation++;
  s_disc_state = state;
  s_discovery_in_progress = state != DISC_REM_DSC;
  s_dsc_in_progress = state == DISC_REM_DSC;
  return true;
}

// A broken link fails its procedures with BLE_HS_ENOTCONN before the app sees
// the disconnect. A procedure started then would outlive the link and, when it
// times out, end a new link that got the same handle.
static bool discovery_callback_current(uint16_t conn_handle,
                                       const struct ble_gatt_error *error,
                                       void *arg) {
  return error->status != BLE_HS_ENOTCONN &&
         conn_handle == s_handles.conn_handle && client_active() &&
         !s_discovery_reconnect_pending &&
         (s_discovery_in_progress || s_dsc_in_progress) &&
         (uintptr_t)arg == s_discovery_generation;
}

static void finish_discovery(void) {
  s_discovery_in_progress = false;
  s_dsc_in_progress = false;
}

static void reconnect_camera_discovery(void) {
  if (s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    return;
  }
  if (!s_discovery_reconnect_pending) {
    s_discovery_reconnect_pending = true;
    s_disconnect_deadline_us = esp_timer_get_time() + DISCONNECT_STUCK_US;
    s_discovery_generation++;
    s_location_enabled = false;
    s_loc_enable_in_flight = false;
    s_loc_enable_generation++;
    s_loc_write_in_flight = false;
    publish_camera_status(true);
    if (s_dsc_retry_initialized) {
      ble_npl_callout_stop(&s_dsc_retry_callout);
    }
  }
  // Keep discovery blocked until DISCONNECT; old procedures may still be live.
  s_last_disc_attempt_us = esp_timer_get_time();
  int rc = ble_gap_terminate(s_handles.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
  if (rc == BLE_HS_ENOTCONN) {
    ESP_LOGW(TAG, "Camera link already gone");
    camera_link_closed();
    return;
  }
  if (rc != 0 && rc != BLE_HS_EALREADY) {
    ESP_LOGW(TAG, "Camera discovery reconnect failed: %d", rc);
  }
  schedule_camera_setup_retry();
}

static bool enc_failure_is_link_loss(int status) {
  return status == BLE_HS_ENOTCONN ||
         status == BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_REM_USER_CONN_TERM) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_LOCAL) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_LMP_LL_RSP_TMO) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_CONN_ESTABLISHMENT);
}

static void drop_unencrypted_camera(bool link_lost) {
  // A broken link says nothing about the key. Limit immediate retries so a
  // camera that keeps dropping cannot block other cameras.
  seen_device_t *dev = current_camera();
  if (link_lost && !dev->retried_link_loss) {
    dev->retried_link_loss = true;
  } else {
    ignore_camera();
  }
  reconnect_camera_discovery();
}

// Encrypts the link with the stored key. Without one, this pairs.
static void start_security(void) {
  s_last_security_attempt_us = esp_timer_get_time();
  struct ble_gap_conn_desc desc;
  int rc = ble_gap_conn_find(s_handles.conn_handle, &desc);
  if (rc == 0) {
    enum peer_bond bond = peer_bond_status(&desc.peer_id_addr);
    if (bond == BOND_ERROR) {
      drop_unencrypted_camera(false);
      return;
    }
    if (bond != BOND_READY && !pairing_allowed()) {
      ESP_LOGW(TAG, "Camera is not paired and the pairing window is closed");
      drop_unencrypted_camera(false);
      return;
    }
    // The NVS store persists new records only when the record count changes.
    // Remove just this incomplete identity before pairing again.
    if (bond == BOND_INCOMPLETE && !delete_peer_bond(&desc.peer_id_addr)) {
      drop_unencrypted_camera(false);
      return;
    }
    rc = ble_gap_security_initiate(s_handles.conn_handle);
    if (rc == BLE_HS_ENOTSUP) {
      // NimBLE can still refuse pairing if its peer key store is full.
      ESP_LOGW(TAG, "Security start unsupported, dropping camera");
      drop_unencrypted_camera(false);
      return;
    }
  }
  if (rc != 0) {
    ESP_LOGW(TAG, "Security start failed: %d", rc);
  }
}

static int discovery_started(int rc) {
  if (rc != 0) {
    finish_discovery();
    ESP_LOGW(TAG, "Discovery start failed: %d", rc);
  }
  return rc;
}

static void start_location_service_discovery(uint16_t conn_handle) {
  if (!begin_discovery(conn_handle, DISC_LOC_SVC)) {
    return;
  }
  ble_uuid128_t svc_uuid;
  make_sony_uuid(0xDD00, 0xDD00, &svc_uuid);
  int rc =
      ble_gattc_disc_svc_by_uuid(conn_handle, &svc_uuid.u, gatt_disc_svc_cb,
                                (void *)(uintptr_t)s_discovery_generation);
  discovery_started(rc);
}

static void mtu_exchange_timed_out(void) {
  ESP_LOGW(TAG, "MTU exchange timed out; reconnecting without it");
  current_camera()->mtu_unanswered = true;
  reconnect_camera_discovery();
}

static int mtu_exchanged_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error, uint16_t mtu,
                            void *arg) {
  if (!discovery_callback_current(conn_handle, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    mtu_exchange_timed_out();
    return 0;
  }
  if (error->status == 0) {
    ESP_LOGI(TAG, "MTU %u", mtu);
  } else {
    ESP_LOGW(TAG, "MTU exchange failed: %d", error->status);
  }
  finish_discovery();
  start_location_service_discovery(conn_handle);
  return 0;
}

// Asks for a larger MTU, so that a location fits in one write, then starts
// discovery. Without it, locations are sent as long writes.
static void start_camera_discovery(uint16_t conn_handle) {
  if (current_camera()->mtu_unanswered) {
    start_location_service_discovery(conn_handle);
    return;
  }
  if (!begin_discovery(conn_handle, DISC_MTU)) {
    return;
  }
  int rc = ble_gattc_exchange_mtu(conn_handle, mtu_exchanged_cb,
                                  (void *)(uintptr_t)s_discovery_generation);
  if (rc != 0) {
    // BLE_HS_EALREADY: the camera has already asked.
    VLOGI("MTU exchange not started: %d", rc);
    finish_discovery();
    start_location_service_discovery(conn_handle);
  }
}

static bool start_remote_service_discovery(uint16_t conn_handle) {
  if (!begin_discovery(conn_handle, DISC_REM_SVC)) {
    return false;
  }
  ble_uuid128_t svc_uuid;
  make_sony_uuid(0xFF00, 0xFF00, &svc_uuid);
  VLOGI("Starting remote service discovery");
  int rc =
      ble_gattc_disc_svc_by_uuid(conn_handle, &svc_uuid.u, gatt_disc_svc_cb,
                                (void *)(uintptr_t)s_discovery_generation);
  return discovery_started(rc) == 0;
}

static int start_char_discovery(uint16_t conn_handle, uint16_t start,
                                 uint16_t end, disc_state_t state) {
  if (!begin_discovery(conn_handle, state)) {
    return 0;
  }
  return discovery_started(ble_gattc_disc_all_chrs(
      conn_handle, start, end, gatt_disc_chrs_cb,
      (void *)(uintptr_t)s_discovery_generation));
}

static void start_all_char_discovery(uint16_t conn_handle) {
  start_char_discovery(conn_handle, 1, 0xFFFF, DISC_ALL_CHR);
}

// Retry failed starts, but stop if the camera has no remote service.
static void discover_remote_service(uint16_t conn_handle) {
  if (s_remote_disc_started ||
      s_location_state.remote_attempts >= SUBSCRIBE_ATTEMPTS_MAX ||
      s_discovery_in_progress || s_dsc_in_progress ||
      s_discovery_reconnect_pending) {
    return;
  }
  s_location_state.remote_attempts++;
  if (s_handles.rem_svc_start != 0) {
    s_remote_disc_started =
        start_char_discovery(conn_handle, s_handles.rem_svc_start,
                             s_handles.rem_svc_end, DISC_REM_CHR) == 0;
  } else {
    s_remote_disc_started = start_remote_service_discovery(conn_handle);
  }
}

static int start_all_service_discovery(uint16_t conn_handle) {
  if (!begin_discovery(conn_handle, DISC_ALL_SVC)) {
    return 0;
  }
  return discovery_started(ble_gattc_disc_all_svcs(
      conn_handle, gatt_disc_all_svc_cb,
      (void *)(uintptr_t)s_discovery_generation));
}

static void start_dd21_read(uint16_t conn_handle) {
  if (s_dd21_in_progress || s_discovery_reconnect_pending) {
    return;
  }
  s_last_dd21_attempt_us = esp_timer_get_time();
  int rc = ble_gattc_read(conn_handle, s_handles.chr_dd21, dd21_read_cb, NULL);
  s_dd21_in_progress = (rc == 0);
  if (rc != 0) {
    ESP_LOGW(TAG, "DD21 read start failed: %d", rc);
  }
}

static int dd21_read_cb(uint16_t conn_handle,
                        const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg) {
  (void)arg;
  if (!client_active() || conn_handle != s_handles.conn_handle ||
      s_discovery_reconnect_pending || error->status == BLE_HS_ENOTCONN) {
    return 0;
  }
  s_dd21_in_progress = false;
  if (error->status != 0 || attr == NULL || attr->om == NULL) {
    ESP_LOGW(TAG, "DD21 read failed: %d", error->status);
    if (s_dd21_retry < 2 && s_handles.chr_dd21 != 0) {
      s_dd21_retry++;
      start_dd21_read(conn_handle);
    }
    return 0;
  }

  // Only byte 4 is used, so a longer reply is fine.
  uint8_t buf[7] = {0};
  uint16_t len = 0;
  int rc = ble_hs_mbuf_to_flat(attr->om, buf, sizeof(buf), &len);
  if (rc != 0 && rc != BLE_HS_EMSGSIZE) {
    ESP_LOGW(TAG, "DD21 read decode failed: %d", rc);
    return 0;
  }
  // Include the offsets if the reply is too short to contain the flag.
  s_require_tz_dst = len < 5 || (buf[4] & 0x02) != 0;
  s_dd21_ready = true;
  ESP_LOGI(TAG, "DD21 flag byte=0x%02X require_tz_dst=%d", buf[4],
           s_require_tz_dst);
  enable_location_updates(conn_handle);
  return 0;
}

static void enable_notifications(uint16_t conn_handle) {
  if (s_handles.cccd_ff02 == 0) {
    ESP_LOGW(TAG, "CCCD handle not found");
    return;
  }
  if (!s_encrypted) {
    s_notify_pending = true;
    VLOGI("Deferring notifications until encryption");
    return;
  }
  if (s_location_state.ff02_attempts >= SUBSCRIBE_ATTEMPTS_MAX) {
    return;
  }
  s_location_state.ff02_attempts++;
  s_cccd_ff02_ctx.handle = s_handles.cccd_ff02;
  s_cccd_ff02_ctx.chr_handle = s_handles.chr_ff02;
  uint8_t val_le[2] = {0x01, 0x00};
  int rc = ble_gattc_write_flat(conn_handle, s_handles.cccd_ff02, val_le,
                                sizeof(val_le), cccd_write_cb,
                                &s_cccd_ff02_ctx);
  if (rc != 0) {
    ESP_LOGW(TAG, "FF02 CCCD write start failed: %d", rc);
    return;
  }
  ESP_LOGI(TAG, "Subscribing to FF02 notifications");
  s_ff02_cccd_sent = true;
  s_notify_pending = false;
}

static int cccd_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  if (!client_active() || conn_handle != s_handles.conn_handle) {
    return 0;
  }
  cccd_ctx_t *ctx = (cccd_ctx_t *)arg;
  const char *label = ctx ? ctx->label : "CCCD";
  if (error->status != 0) {
    s_ff02_cccd_sent = false;
    ESP_LOGW(TAG, "%s CCCD write failed: %d", label, error->status);
    return 0;
  }
  ESP_LOGI(TAG, "%s CCCD write ok", label);
#if ALPHALOC_VERBOSE
  if (ctx) {
    int rc = ble_gattc_read(conn_handle, ctx->handle, cccd_read_cb, ctx);
    if (rc != 0) {
      ESP_LOGW(TAG, "%s CCCD read start failed: %d", label, rc);
    }
  }
#endif
  return 0;
}

#if ALPHALOC_VERBOSE
static int cccd_read_cb(uint16_t conn_handle,
                        const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg) {
  (void)conn_handle;
  cccd_ctx_t *ctx = (cccd_ctx_t *)arg;
  const char *label = ctx ? ctx->label : "CCCD";
  if (error->status != 0 || attr == NULL || attr->om == NULL) {
    ESP_LOGW(TAG, "%s CCCD read failed: %d", label, error->status);
    return 0;
  }
  uint8_t buf[2] = {0};
  int rc = ble_hs_mbuf_to_flat(attr->om, buf, sizeof(buf), NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "%s CCCD read decode failed: %d", label, rc);
    return 0;
  }
  uint16_t val = (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
  ESP_LOGI(TAG, "%s CCCD value=0x%04X", label, val);
  return 0;
}
#endif

static void try_start_ff02_dsc(uint16_t conn_handle) {
  if (conn_handle == BLE_HS_CONN_HANDLE_NONE ||
      conn_handle != s_handles.conn_handle) {
    return;
  }
  if (s_handles.chr_ff02 == 0 || s_handles.cccd_ff02 != 0) {
    return;
  }
  if (s_dsc_in_progress || s_discovery_in_progress ||
      s_discovery_reconnect_pending) {
    s_dsc_pending_ff02 = true;
    return;
  }
  if (!s_encrypted) {
    s_dsc_pending_ff02 = true;
    schedule_dsc_retry();
    return;
  }
  uint16_t end = s_handles.end_ff02
                     ? s_handles.end_ff02
                     : (s_handles.rem_svc_end ? s_handles.rem_svc_end : 0xFFFF);
  if (end <= s_handles.chr_ff02) {
    s_dsc_pending_ff02 = false;
    ESP_LOGW(TAG, "FF02 has no descriptor range");
    return;
  }
  if (!begin_discovery(conn_handle, DISC_REM_DSC)) {
    return;
  }
  s_dsc_target = DSC_FF02;
  int rc = ble_gattc_disc_all_dscs(conn_handle, s_handles.chr_ff02, end,
                                   gatt_disc_dsc_cb,
                                   (void *)(uintptr_t)s_discovery_generation);
  if (rc == 0) {
    s_dsc_pending_ff02 = false;
    return;
  }
  finish_discovery();
  s_dsc_target = DSC_NONE;
  s_dsc_pending_ff02 = true;
  ESP_LOGW(TAG, "Descriptor discovery start failed: %d", rc);
  schedule_dsc_retry();
}

static void try_start_pending_dsc(uint16_t conn_handle) {
  if (s_dsc_in_progress) {
    return;
  }
  if (s_dsc_pending_ff02) {
    try_start_ff02_dsc(conn_handle);
  }
}

static void dsc_retry_cb(struct ble_npl_event *event) {
  (void)event;
  if (!client_active() || s_discovery_reconnect_pending ||
      s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE ||
      !s_dsc_pending_ff02 || s_dsc_in_progress) {
    return;
  }
  if (!s_encrypted || s_discovery_in_progress) {
    schedule_dsc_retry();
    return;
  }
  if (s_dsc_retry_count >= 4) {
    s_dsc_pending_ff02 = false;
    ESP_LOGW(TAG, "FF02 descriptor discovery retries exhausted");
    return;
  }
  s_dsc_retry_count++;
  try_start_pending_dsc(s_handles.conn_handle);
}

static void schedule_dsc_retry(void) {
  if (!s_dsc_retry_initialized || !client_active() ||
      s_discovery_reconnect_pending ||
      s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    return;
  }
  int rc = ble_npl_callout_reset(&s_dsc_retry_callout,
                                ble_npl_time_ms_to_ticks32(500));
  if (rc != 0) {
    ESP_LOGW(TAG, "Descriptor retry scheduling failed: %d", rc);
  }
}

// The focus callback sends the current fix immediately.
static void run_focus_callback(void) {
  portENTER_CRITICAL(&s_client_lock);
  ble_focus_cb_t cb = s_focus_cb;
  void *ctx = s_focus_ctx;
  portEXIT_CRITICAL(&s_client_lock);
  if (cb) {
    cb(ctx);
  }
}

static bool location_refused(int status) {
  return status == BLE_HS_ATT_ERR(ATT_ERR_LOCATION_LINK_OFF) ||
         status == BLE_HS_ATT_ERR(ATT_ERR_LOCATION_LOCKED);
}

// Stops sending until the setup retry has enabled location again.
static void suspend_location(bool refused) {
  s_location_enabled = false;
  // Late DD30/DD31 replies must not override a newer link-off notification.
  s_loc_enable_in_flight = false;
  s_loc_enable_generation++;
  s_location_state.refused = refused;
  s_location_state.writes_rejected = !refused;
  s_last_loc_enable_attempt_us = esp_timer_get_time();
  publish_camera_status(true);
  schedule_camera_setup_retry();
}

// Once per link, even if location linking is toggled or GPS has no fix.
static void restore_conn_interval(void) {
  if (!s_using_setup_interval) {
    return;
  }
  s_using_setup_interval = false;
  const struct ble_gap_upd_params params = {
      .itvl_min = BLE_GAP_INITIAL_CONN_ITVL_MIN,
      .itvl_max = BLE_GAP_INITIAL_CONN_ITVL_MAX,
      .latency = BLE_GAP_INITIAL_CONN_LATENCY,
      .supervision_timeout = BLE_GAP_INITIAL_SUPERVISION_TIMEOUT,
      .min_ce_len = BLE_GAP_INITIAL_CONN_MIN_CE_LEN,
      .max_ce_len = BLE_GAP_INITIAL_CONN_MAX_CE_LEN,
  };
  int rc = ble_gap_update_params(s_handles.conn_handle, &params);
  if (rc != 0) {
    ESP_LOGW(TAG, "Connection interval update failed: %d", rc);
  }
}

static void location_enable_failed(const char *label, int status) {
  s_loc_enable_in_flight = false;
  s_last_loc_enable_attempt_us = esp_timer_get_time();
  s_location_state.refused = location_refused(status);
  ESP_LOGW(TAG, "%s write failed: status=%d encrypted=%d%s", label, status,
           s_encrypted,
           s_location_state.refused
               ? "; location linking is off or used by another device"
               : "");
  if (s_location_state.refused) {
    // The camera can stay connected indefinitely with linking off.
    restore_conn_interval();
  }
}

static void location_updates_enabled(void) {
  s_loc_enable_in_flight = false;
  s_location_state.refused = false;
  // Count anew: rejections before enabling say nothing about the next write.
  s_location_state.write_failures = 0;
  s_location_state.write_started = false;
  s_location_enabled = true;
  publish_camera_status(false);
  ESP_LOGI(TAG, "Location updates enabled");
  // Don't wait for the next publisher tick: photos taken right after power-on
  // should already be tagged.
  run_focus_callback();
  restore_conn_interval();
}

static int dd31_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  if (!client_active() || conn_handle != s_handles.conn_handle ||
      !s_loc_enable_in_flight ||
      (uintptr_t)arg != s_loc_enable_generation) {
    return 0;
  }
  if (error->status != 0 || !s_encrypted) {
    location_enable_failed("DD31", error->status);
    return 0;
  }
  location_updates_enabled();
  return 0;
}

static int dd30_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  if (!client_active() || conn_handle != s_handles.conn_handle ||
      !s_loc_enable_in_flight ||
      (uintptr_t)arg != s_loc_enable_generation) {
    return 0;
  }
  if (error->status != 0 || !s_encrypted) {
    location_enable_failed("DD30", error->status);
    return 0;
  }
  uint8_t on = 0x01;
  ESP_LOGI(TAG, "Enabling location updates");
  int rc = ble_gattc_write_flat(conn_handle, s_handles.chr_dd31, &on,
                                sizeof(on), dd31_write_cb, arg);
  if (rc != 0) {
    s_loc_enable_in_flight = false;
    s_last_loc_enable_attempt_us = esp_timer_get_time();
    ESP_LOGW(TAG, "DD31 write start failed: %d", rc);
  }
  return 0;
}

// Older camera firmware has neither DD30 nor DD31 and takes locations without
// them. Trust that only after a complete listing without errors.
static bool location_lock_absent(void) {
  return s_handles.loc_chrs_complete && s_handles.chr_dd30 == 0 &&
         s_handles.chr_dd31 == 0;
}

// Without DD21, the camera cannot say whether it wants the time offsets.
static bool location_flags_absent(void) {
  return s_handles.loc_chrs_complete && s_handles.chr_dd21 == 0;
}

static void enable_location_updates(uint16_t conn_handle) {
  if (conn_handle == BLE_HS_CONN_HANDLE_NONE ||
      conn_handle != s_handles.conn_handle || s_loc_enable_in_flight ||
      s_discovery_reconnect_pending ||
      s_location_enabled || s_discovery_in_progress || s_dsc_in_progress ||
      s_dsc_pending_ff02) {
    return;
  }
  if (s_handles.chr_dd21 != 0) {
    if (!s_encrypted) {
      s_dd21_pending = true;
      VLOGI("Deferring DD21 read until encryption");
    } else if (!s_dd21_ready) {
      s_dd21_pending = false;
      start_dd21_read(conn_handle);
    }
  } else if (location_flags_absent() && !s_dd21_ready) {
    ESP_LOGI(TAG, "Camera has no DD21; sending the time offsets");
    s_require_tz_dst = true;
    s_dd21_ready = true;
  }
  if (!s_encrypted || !s_dd21_ready) {
    VLOGI("Deferring DD30/DD31 writes until encrypted and DD21 read");
    return;
  }
  if (location_lock_absent()) {
    ESP_LOGI(TAG, "Camera has no DD30/DD31; skipping unlock");
    s_loc_enable_generation++;
    location_updates_enabled();
    return;
  }
  if (s_handles.chr_dd30 == 0 || s_handles.chr_dd31 == 0) {
    return;
  }
  s_last_loc_enable_attempt_us = esp_timer_get_time();
  s_loc_enable_in_flight = true;
  s_loc_enable_generation++;
  uint8_t on = 0x01;
  ESP_LOGI(TAG, "Unlocking location");
  int rc = ble_gattc_write_flat(
      conn_handle, s_handles.chr_dd30, &on, sizeof(on), dd30_write_cb,
      (void *)(uintptr_t)s_loc_enable_generation);
  if (rc != 0) {
    s_loc_enable_in_flight = false;
    ESP_LOGW(TAG, "DD30 write start failed: %d", rc);
  }
}

static bool location_characteristics_discovered(void) {
  return s_handles.chr_dd11 != 0 &&
         (s_handles.chr_dd21 != 0 || location_flags_absent()) &&
         ((s_handles.chr_dd30 != 0 && s_handles.chr_dd31 != 0) ||
          location_lock_absent());
}

static void retry_camera_setup(void) {
  if (s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    return;
  }

  int64_t now = esp_timer_get_time();
  if (s_discovery_reconnect_pending) {
    if (now - s_last_disc_attempt_us > 3000000) {
      reconnect_camera_discovery();
    }
    return;
  }
  if (!s_encrypted) {
    if (now - s_last_security_attempt_us <= 3000000) {
      return;
    }
    ESP_LOGI(TAG, "Retrying BLE security");
    start_security();
    return;
  }

  if (s_discovery_in_progress && s_disc_state == DISC_MTU &&
      now - s_last_disc_attempt_us > MTU_ANSWER_TIMEOUT_US) {
    mtu_exchange_timed_out();
    return;
  }

  if (s_discovery_in_progress || s_dsc_in_progress || s_dsc_pending_ff02 ||
      s_dd21_in_progress || s_loc_enable_in_flight) {
    return;
  }

  if (!location_characteristics_discovered()) {
    if (now - s_last_disc_attempt_us <= 3000000) {
      return;
    }
    reset_camera_setup_state();
    s_last_disc_attempt_us = now;
    ESP_LOGI(TAG, "Retrying camera service discovery");
    start_location_service_discovery(s_handles.conn_handle);
    return;
  }

  if (!s_dd21_ready) {
    if (now - s_last_dd21_attempt_us <= 3000000) {
      return;
    }
    ESP_LOGI(TAG, "Retrying DD21 read");
    start_dd21_read(s_handles.conn_handle);
    return;
  }

  int64_t retry_us = s_location_state.refused ? LOCATION_REFUSED_RETRY_US
                                              : LOCATION_RETRY_US;
  if (!s_location_enabled && now - s_last_loc_enable_attempt_us > retry_us) {
    s_last_loc_enable_attempt_us = now;
    ESP_LOGI(TAG, "Retrying location enable");
    enable_location_updates(s_handles.conn_handle);
  }
}

static void schedule_camera_setup_retry(void) {
  if (!s_setup_retry_initialized || !client_active() ||
      s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    return;
  }
  int rc = ble_npl_callout_reset(&s_setup_retry_callout,
                                ble_npl_time_ms_to_ticks32(1000));
  if (rc != 0) {
    ESP_LOGW(TAG, "Camera setup retry scheduling failed: %d", rc);
  }
}

static void camera_setup_retry_cb(struct ble_npl_event *event) {
  (void)event;
  if (!client_active()) {
    return;
  }
  // Without a usable fix after re-enabling, the camera has nothing to accept.
  // Sample before retrying: cameras without DD30/DD31 enable synchronously
  // and their first write is queued for the next host event.
  bool idle = s_location_enabled && !s_location_state.write_started;
  retry_camera_setup();
  if (s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    return; // The retry found the link gone. Do not start a new deadline.
  }
  if (s_encrypted && s_location_enabled && s_dd21_ready &&
      location_characteristics_discovered() && !s_discovery_in_progress &&
      !s_dsc_in_progress && !s_dsc_pending_ff02 &&
      (!s_location_state.writes_rejected || idle)) {
    s_setup_deadline_us = 0;
    return;
  }
  // The camera works but does not want locations now. Reconnecting would not
  // help, so keep the link and wait.
  if (s_location_state.refused) {
    s_setup_deadline_us = 0;
    schedule_camera_setup_retry();
    return;
  }
  // Without a deadline a camera that never pairs or lacks the location
  // service would hold the link forever and block scanning for others.
  int64_t now = esp_timer_get_time();
  if (s_setup_deadline_us == 0) {
    s_setup_deadline_us = now + CAMERA_SETUP_TIMEOUT_US;
  } else if (now > s_setup_deadline_us && !s_discovery_reconnect_pending) {
    ESP_LOGW(TAG, "Camera setup timed out; disconnecting");
    reconnect_camera_discovery();
  }
  schedule_camera_setup_retry();
}

static int gatt_disc_svc_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            const struct ble_gatt_svc *svc, void *arg) {
  if (!discovery_callback_current(conn_handle, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Service discovery timed out; reconnecting");
    reconnect_camera_discovery();
    return 0;
  }
  if (error->status != 0) {
    finish_discovery();
  }
  if (error->status == 0 && svc != NULL) {
    if (s_disc_state == DISC_LOC_SVC) {
      if (s_handles.loc_svc_start == 0) {
        s_handles.loc_svc_start = svc->start_handle;
        s_handles.loc_svc_end = svc->end_handle;
        VLOGI("Location service found: start=%u end=%u", svc->start_handle,
              svc->end_handle);
      }
    } else if (s_disc_state == DISC_REM_SVC) {
      if (s_handles.rem_svc_start == 0) {
        s_handles.rem_svc_start = svc->start_handle;
        s_handles.rem_svc_end = svc->end_handle;
        VLOGI("Remote service found: start=%u end=%u", svc->start_handle,
              svc->end_handle);
      }
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (s_disc_state == DISC_LOC_SVC && s_handles.loc_svc_start != 0) {
      return start_char_discovery(
          conn_handle, s_handles.loc_svc_start, s_handles.loc_svc_end,
          DISC_LOC_CHR);
    }
    if (s_disc_state == DISC_LOC_SVC && s_handles.loc_svc_start == 0) {
      VLOGI("Location service not found by UUID, falling back to all services");
      return start_all_service_discovery(conn_handle);
    }
    if (s_disc_state == DISC_REM_SVC && s_handles.rem_svc_start != 0) {
      return start_char_discovery(
          conn_handle, s_handles.rem_svc_start, s_handles.rem_svc_end,
          DISC_REM_CHR);
    }
    if (s_disc_state == DISC_REM_SVC && s_handles.rem_svc_start == 0) {
      VLOGI("Remote service not found by UUID, falling back to all services");
      return start_all_service_discovery(conn_handle);
    }
  }
  if (error->status != BLE_HS_EDONE) {
    if (s_disc_state == DISC_LOC_SVC && s_handles.loc_svc_start != 0) {
      ESP_LOGW(TAG, "Location service discovery ended with %d; continuing",
               error->status);
      return start_char_discovery(
          conn_handle, s_handles.loc_svc_start, s_handles.loc_svc_end,
          DISC_LOC_CHR);
    }
    if (s_disc_state == DISC_REM_SVC && s_handles.rem_svc_start != 0) {
      ESP_LOGW(TAG, "Remote service discovery ended with %d; continuing",
               error->status);
      return start_char_discovery(
          conn_handle, s_handles.rem_svc_start, s_handles.rem_svc_end,
          DISC_REM_CHR);
    }
    if (s_disc_state == DISC_LOC_SVC) {
      ESP_LOGW(TAG,
               "Location service discovery failed with %d; scanning all services",
               error->status);
      return start_all_service_discovery(conn_handle);
    }
    if (s_disc_state == DISC_REM_SVC) {
      ESP_LOGW(TAG,
               "Remote service discovery failed with %d; scanning all services",
               error->status);
      return start_all_service_discovery(conn_handle);
    }
    VLOGW("Service discovery error=%d state=%d", error->status, s_disc_state);
  }
  return error->status;
}

static int gatt_disc_all_svc_cb(uint16_t conn_handle,
                                const struct ble_gatt_error *error,
                                const struct ble_gatt_svc *svc, void *arg) {
  if (!discovery_callback_current(conn_handle, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Full service discovery timed out; reconnecting");
    reconnect_camera_discovery();
    return 0;
  }
  if (error->status != 0) {
    finish_discovery();
  }
  if (error->status == 0 && svc != NULL) {
    if ((uuid_matches(&svc->uuid, 0xDD00, 0xDD00) ||
         uuid16_matches(&svc->uuid, 0xDD00)) &&
        s_handles.loc_svc_start == 0) {
      s_handles.loc_svc_start = svc->start_handle;
      s_handles.loc_svc_end = svc->end_handle;
      VLOGI("Location service found in all-svc: start=%u end=%u",
            svc->start_handle, svc->end_handle);
    } else if ((uuid_matches(&svc->uuid, 0xFF00, 0xFF00) ||
                uuid16_matches(&svc->uuid, 0xFF00)) &&
               s_handles.rem_svc_start == 0) {
      s_handles.rem_svc_start = svc->start_handle;
      s_handles.rem_svc_end = svc->end_handle;
      VLOGI("Remote service found in all-svc: start=%u end=%u",
            svc->start_handle, svc->end_handle);
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (s_handles.loc_svc_start != 0 && s_handles.chr_dd11 == 0) {
      return start_char_discovery(
          conn_handle, s_handles.loc_svc_start, s_handles.loc_svc_end,
          DISC_LOC_CHR);
    }
    if (s_handles.rem_svc_start != 0) {
      return start_char_discovery(
          conn_handle, s_handles.rem_svc_start, s_handles.rem_svc_end,
          DISC_REM_CHR);
    }
    if (s_handles.chr_dd11 != 0) {
      // The full characteristic scan only looks for location characteristics.
      ESP_LOGI(TAG, "Remote service not found; no focus notifications");
      return 0;
    }
    ESP_LOGW(TAG,
             "Sony services not found in all-svc scan; scanning all characteristics");
    start_all_char_discovery(conn_handle);
    return 0;
  }
  return error->status;
}

static bool uuid_matches(const ble_uuid_any_t *uuid, uint16_t first,
                         uint16_t second) {
  ble_uuid128_t target;
  make_sony_uuid(first, second, &target);
  return ble_uuid_cmp(&uuid->u, &target.u) == 0;
}

static bool uuid16_matches(const ble_uuid_any_t *uuid, uint16_t short_uuid) {
  return uuid->u.type == BLE_UUID_TYPE_16 && uuid->u16.value == short_uuid;
}

static int gatt_disc_chrs_cb(uint16_t conn_handle,
                             const struct ble_gatt_error *error,
                             const struct ble_gatt_chr *chr, void *arg) {
  if (!discovery_callback_current(conn_handle, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Characteristic discovery timed out; reconnecting");
    reconnect_camera_discovery();
    return 0;
  }
  if (error->status != 0) {
    finish_discovery();
  }
  if (error->status == 0 && chr != NULL) {
    if (s_last_chr_interest == 1 && s_handles.end_ff02 == 0 &&
        chr->def_handle > 0) {
      s_handles.end_ff02 = (uint16_t)(chr->def_handle - 1);
      s_last_chr_interest = 0;
    }
    if (s_handles.chr_dd01 != 0 && s_handles.end_dd01 == 0 &&
        chr->def_handle > s_handles.chr_dd01) {
      s_handles.end_dd01 = (uint16_t)(chr->def_handle - 1);
    }
    if (s_disc_state == DISC_LOC_CHR || s_disc_state == DISC_ALL_CHR) {
      if (uuid_matches(&chr->uuid, 0xDD01, 0xDD00) ||
          uuid16_matches(&chr->uuid, 0xDD01)) {
        s_handles.chr_dd01 = chr->val_handle;
        VLOGI("Found DD01 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD11, 0xDD00) ||
          uuid16_matches(&chr->uuid, 0xDD11)) {
        s_handles.chr_dd11 = chr->val_handle;
        VLOGI("Found DD11 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD21, 0xDD00) ||
                 uuid16_matches(&chr->uuid, 0xDD21)) {
        s_handles.chr_dd21 = chr->val_handle;
        VLOGI("Found DD21 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD30, 0xDD00) ||
                 uuid16_matches(&chr->uuid, 0xDD30)) {
        s_handles.chr_dd30 = chr->val_handle;
        VLOGI("Found DD30 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD31, 0xDD00) ||
                 uuid16_matches(&chr->uuid, 0xDD31)) {
        s_handles.chr_dd31 = chr->val_handle;
        VLOGI("Found DD31 handle=%u", chr->val_handle);
      }
    } else if (s_disc_state == DISC_REM_CHR) {
      if (uuid_matches(&chr->uuid, 0xFF02, 0xFF00) ||
          uuid16_matches(&chr->uuid, 0xFF02)) {
        s_handles.chr_ff02 = chr->val_handle;
        VLOGI("Found FF02 handle=%u props=0x%02X (remote svc)", chr->val_handle,
              chr->properties);
        s_last_chr_interest = 1;
      }
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (s_last_chr_interest == 1 && s_handles.end_ff02 == 0) {
      s_handles.end_ff02 =
          s_handles.rem_svc_end ? s_handles.rem_svc_end : 0xFFFF;
    }
    s_last_chr_interest = 0;
    if (s_disc_state == DISC_LOC_CHR || s_disc_state == DISC_ALL_CHR) {
      s_handles.loc_chrs_complete = true;
    }
    if (s_disc_state == DISC_LOC_CHR && s_handles.chr_dd11 == 0) {
      VLOGI("DD11 not found in service range, scanning all characteristics");
      start_all_char_discovery(conn_handle);
      return 0;
    }
    if (s_disc_state == DISC_LOC_CHR || s_disc_state == DISC_ALL_CHR) {
      if (s_handles.chr_dd11 == 0) {
        ESP_LOGW(TAG, "DD11 not found in full characteristic scan");
      }
      // Remote discovery follows the first accepted location.
      enable_location_updates(conn_handle);
      return 0;
    }
    if (s_disc_state == DISC_REM_CHR) {
      if (s_handles.chr_ff02 != 0) {
        try_start_ff02_dsc(conn_handle);
        return 0;
      }
      ESP_LOGW(TAG, "FF02 not found in remote service");
    }
  }
  if (error->status != BLE_HS_EDONE) {
    VLOGW("Characteristic discovery error=%d state=%d", error->status,
          s_disc_state);
  }
  return error->status;
}

static int gatt_disc_dsc_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            uint16_t chr_val_handle,
                            const struct ble_gatt_dsc *dsc, void *arg) {
  if (!discovery_callback_current(conn_handle, error, arg) ||
      chr_val_handle != s_handles.chr_ff02 ||
      s_dsc_target != DSC_FF02 || !s_dsc_in_progress) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "FF02 descriptor discovery timed out; reconnecting");
    reconnect_camera_discovery();
    return 0;
  }
  if (error->status == 0 && dsc != NULL) {
    if (dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
        dsc->uuid.u16.value == BLE_GATT_DSC_CLT_CFG_UUID16) {
      if (chr_val_handle == s_handles.chr_ff02) {
        s_handles.cccd_ff02 = dsc->handle;
        VLOGI("Found FF02 CCCD handle=%u", dsc->handle);
      }
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    finish_discovery();
    s_dsc_target = DSC_NONE;
    s_dsc_pending_ff02 = false;
    s_ff02_cccd_deferred = s_handles.cccd_ff02 != 0;
    if (!s_ff02_cccd_deferred) {
      ESP_LOGW(TAG, "FF02 CCCD not found; notifications unavailable");
    }
    subscribe_ff02();
  } else if (error->status != 0) {
    ESP_LOGW(TAG, "FF02 descriptor discovery failed: %d", error->status);
    finish_discovery();
    s_dsc_target = DSC_NONE;
    s_handles.cccd_ff02 = 0;
    s_dsc_pending_ff02 = true;
    schedule_dsc_retry();
  }
  return error->status;
}

static int dd01_cccd_write_cb(uint16_t conn_handle,
                              const struct ble_gatt_error *error,
                              struct ble_gatt_attr *attr, void *arg) {
  (void)conn_handle;
  (void)attr;
  (void)arg;
  if (error->status != 0) {
    ESP_LOGW(TAG, "DD01 CCCD write failed: %d", error->status);
  } else {
    ESP_LOGI(TAG, "DD01 notifications enabled");
  }
  return 0;
}

static int dd01_dsc_cb(uint16_t conn_handle,
                       const struct ble_gatt_error *error,
                       uint16_t chr_val_handle,
                       const struct ble_gatt_dsc *dsc, void *arg) {
  (void)arg;
  if (!client_active() || conn_handle != s_handles.conn_handle ||
      chr_val_handle != s_handles.chr_dd01) {
    return 0;
  }
  if (error->status == 0 && dsc != NULL) {
    if (dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
        dsc->uuid.u16.value == BLE_GATT_DSC_CLT_CFG_UUID16) {
      s_handles.cccd_dd01 = dsc->handle;
    }
    return 0;
  }
  if (error->status != BLE_HS_EDONE || s_handles.cccd_dd01 == 0) {
    ESP_LOGW(TAG, "DD01 CCCD not found: %d", error->status);
    return 0;
  }
  uint8_t val_le[2] = {0x01, 0x00};
  int rc = ble_gattc_write_flat(conn_handle, s_handles.cccd_dd01, val_le,
                                sizeof(val_le), dd01_cccd_write_cb, NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "DD01 CCCD write start failed: %d", rc);
  }
  return 0;
}

// DD01 reports location linking being switched on or off on the camera.
static void subscribe_dd01(void) {
  if (s_location_state.dd01_started || s_handles.chr_dd01 == 0 ||
      s_location_state.dd01_attempts >= SUBSCRIBE_ATTEMPTS_MAX ||
      s_discovery_in_progress || s_dsc_in_progress) {
    return;
  }
  uint16_t end = s_handles.end_dd01 ? s_handles.end_dd01
                                    : s_handles.loc_svc_end;
  if (end <= s_handles.chr_dd01) {
    s_location_state.dd01_started = true;
    ESP_LOGW(TAG, "DD01 has no descriptor range");
    return;
  }
  s_location_state.dd01_attempts++;
  int rc = ble_gattc_disc_all_dscs(s_handles.conn_handle, s_handles.chr_dd01,
                                   end, dd01_dsc_cb, NULL);
  s_location_state.dd01_started = rc == 0;
  if (rc != 0) {
    ESP_LOGW(TAG, "DD01 descriptor discovery start failed: %d", rc);
  }
}

// Called after FF02 discovery and on subsequent accepted locations.
static void subscribe_ff02(void) {
  // Written only by this task.
  if (s_client.last_accept_us == 0) {
    return;
  }
  if (s_ff02_cccd_deferred && !s_ff02_cccd_sent && s_encrypted &&
      s_handles.cccd_ff02 != 0) {
    enable_notifications(s_handles.conn_handle);
  }
}

static void handle_dd01_notification(const struct os_mbuf *om) {
  static const uint8_t prefix[] = {0x03, 0x01, 0x02};
  if (om->om_len != sizeof(prefix) + 1 ||
      memcmp(om->om_data, prefix, sizeof(prefix)) != 0) {
    return;
  }
  if (om->om_data[3] == 0x00) {
    ESP_LOGW(TAG, "Location linking switched off on the camera");
    suspend_location(true);
  } else if (om->om_data[3] == 0x01) {
    ESP_LOGI(TAG, "Location linking switched on on the camera");
    enable_location_updates(s_handles.conn_handle);
  }
}

// A direct queue put could block the host task if its queue is full.
// The caller claims the wakeup under s_client_lock before arming the timer.
static bool schedule_location_send(void) {
  int rc = ble_npl_callout_reset(&s_location_callout,
                                ble_npl_time_ms_to_ticks32(1));
  if (rc != 0) {
    portENTER_CRITICAL(&s_client_lock);
    s_client.pending = false;
    s_client.wakeup_pending = false;
    portEXIT_CRITICAL(&s_client_lock);
    ESP_LOGW(TAG, "Location send scheduling failed: %d", rc);
    return false;
  }
  return true;
}

static void location_write_result(const struct ble_gatt_error *error) {
  if (error->status == 0) {
    VLOGI("Location accepted");
    current_camera()->service_changes = 0;
    portENTER_CRITICAL(&s_client_lock);
    s_client.last_accept_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_client_lock);
    s_location_state.writes_rejected = false;
    if (s_location_state.write_failures != 0) {
      ESP_LOGI(TAG, "Camera accepts locations again");
      s_location_state.write_failures = 0;
      publish_camera_status(false);
    }
    subscribe_dd01();
    discover_remote_service(s_handles.conn_handle);
    subscribe_ff02();
    return;
  }
  bool refused = location_refused(error->status);
  if (refused) {
    s_location_state.write_failures = LOCATION_WRITE_FAILURES_MAX;
  } else if (s_location_state.write_failures < LOCATION_WRITE_FAILURES_MAX) {
    s_location_state.write_failures++;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Camera did not answer the location write: failures=%u",
             s_location_state.write_failures);
  } else {
    ESP_LOGW(TAG, "Camera rejected location: status=%d failures=%u",
             error->status, s_location_state.write_failures);
  }
  if (s_location_state.write_failures >= LOCATION_WRITE_FAILURES_MAX) {
    suspend_location(refused);
  }
}

static int location_write_cb(uint16_t conn_handle,
                             const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  if (!s_loc_write_in_flight || conn_handle != s_handles.conn_handle ||
      (uintptr_t)arg != s_loc_write_generation) {
    return 0;
  }
  // An old enable's answer still releases its write, but cannot change the
  // current link status. A refusal clears the mailbox before we check it.
  if (client_active() && s_location_enabled &&
      s_loc_write_generation == s_loc_enable_generation &&
      error->status != BLE_HS_ENOTCONN) {
    location_write_result(error);
  }
  s_loc_write_in_flight = false;
  if (error->status == BLE_HS_ENOTCONN) {
    return 0;
  }
  portENTER_CRITICAL(&s_client_lock);
  bool wakeup = s_client.pending && !s_client.wakeup_pending;
  if (wakeup) {
    s_client.wakeup_pending = true;
  }
  portEXIT_CRITICAL(&s_client_lock);
  if (wakeup) {
    schedule_location_send();
  }
  return 0;
}

static void location_start_failed(int rc) {
  ESP_LOGW(TAG, "Location write start failed: %d", rc);
  if (rc == BLE_HS_ENOTCONN) {
    return; // The disconnect event will clear the link.
  }
  if (++s_location_state.start_failures >= LOCATION_START_FAILURES_MAX) {
    ESP_LOGW(TAG, "Location writes cannot be started, reconnecting");
    reconnect_camera_discovery();
  }
}

static bool send_location_on_host(const gps_fix_t *fix) {
  if (!client_active() || !s_encrypted || s_discovery_reconnect_pending) {
    return false;
  }
  if (s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    VLOGW("Skip location send: no connection");
    return false;
  }
  if (!s_location_enabled) {
    VLOGW("Skip location send: location updates not enabled");
    return false;
  }
  if (s_handles.chr_dd21 != 0 && !s_dd21_ready) {
    VLOGW("Skip location send: DD21 not ready");
    return false;
  }
  if (s_handles.chr_dd11 == 0) {
    VLOGW("Skip location send: DD11 not discovered");
    return false;
  }
  app_config_t cfg;
  int16_t tz_off_min = s_tz_off_min;
  int16_t dst_off_min = s_dst_off_min;
  config_set_defaults(&cfg);
  if (s_cfg) {
    if (!config_get_snapshot(s_cfg, &cfg)) {
      ESP_LOGW(TAG, "Location send skipped: configuration unavailable");
      return false;
    }
    tz_off_min = cfg.tz_offset_min;
    dst_off_min = cfg.dst_offset_min;
  }
  // A fix may expire while waiting for the host queue to drain.
  int64_t now = esp_timer_get_time();
  if (!gps_fix_usable(fix, now, cfg.max_gps_age_s)) {
    VLOGW("Skip location send: GPS fix expired");
    return false;
  }
  int64_t age_us = now - fix->last_fix_time_us;
  int64_t window_us = 2LL * cfg.gps_interval_ms * 1000LL;
  if (window_us < ACCEPT_WINDOW_MIN_US) {
    window_us = ACCEPT_WINDOW_MIN_US;
  }
  portENTER_CRITICAL(&s_client_lock);
  s_client.accept_window_us = window_us + ACCEPT_WINDOW_MARGIN_US;
  portEXIT_CRITICAL(&s_client_lock);
  // A retained position keeps its last fix time; send the current time instead
  // so a camera using it for clock correction is not set back.
  gps_fix_t current = *fix;
  gps_fix_advance_time(&current, (uint32_t)(age_us / 1000000LL));
  if (cfg.tz_rule[0] != '\0' &&
      !timezone_get_offsets(cfg.tz_rule, current.year, current.month,
                            current.day, current.hour, current.minute,
                            &tz_off_min, &dst_off_min)) {
    ESP_LOGW(TAG, "Time zone rule failed; using manual offsets");
  }
  uint8_t payload[LOCATION_PAYLOAD_MAX];
  size_t payload_len = 0;
  if (!location_payload_build(&current, s_require_tz_dst, tz_off_min,
                              dst_off_min, payload, &payload_len)) {
    ESP_LOGW(TAG, "Location payload unavailable");
    return false;
  }
  uint16_t mtu = ble_att_mtu(s_handles.conn_handle);
  uint16_t max_payload = mtu > 3 ? (uint16_t)(mtu - 3) : 0;
  int rc = 0;
  if (!client_active()) {
    return false;
  }
  if (payload_len > max_payload) {
    struct os_mbuf *om = ble_hs_mbuf_from_flat(payload, (uint16_t)payload_len);
    if (om == NULL) {
      location_start_failed(BLE_HS_ENOMEM);
      return false;
    }
    rc = ble_gattc_write_long(s_handles.conn_handle, s_handles.chr_dd11, 0, om,
                              location_write_cb,
                              (void *)(uintptr_t)s_loc_enable_generation);
  } else {
    rc = ble_gattc_write_flat(s_handles.conn_handle, s_handles.chr_dd11,
                              payload, payload_len, location_write_cb,
                              (void *)(uintptr_t)s_loc_enable_generation);
  }
#if ALPHALOC_VERBOSE
  if (!s_payload_logged) {
    s_payload_logged = true;
    ESP_LOGI(TAG, "Location payload (%u bytes):", (unsigned)payload_len);
    ESP_LOG_BUFFER_HEX(TAG, payload, payload_len);
  }
#endif
  VLOGI("Location write %s (%u bytes)", rc == 0 ? "started" : "failed",
        (unsigned)payload_len);
  if (rc != 0) {
    location_start_failed(rc);
    return false;
  }
  s_location_state.start_failures = 0;
  s_location_state.write_started = true;
  s_loc_write_generation = s_loc_enable_generation;
  s_loc_write_in_flight = true;
  return true;
}

static void location_send_cb(struct ble_npl_event *event) {
  (void)event;
  gps_fix_t fix;
  portENTER_CRITICAL(&s_client_lock);
  bool pending = s_client.active && s_client.ready && s_client.pending;
  bool send = pending && !s_loc_write_in_flight;
  if (send) {
    fix = s_client.fix;
  }
  // Keep only the newest fix while the previous write awaits its answer.
  s_client.pending = pending && s_loc_write_in_flight;
  s_client.wakeup_pending = false;
  portEXIT_CRITICAL(&s_client_lock);
  if (send) {
    send_location_on_host(&fix);
  }
}

bool ble_client_send_location(const gps_fix_t *fix) {
  if (!fix || !fix->valid) {
    return false;
  }
  portENTER_CRITICAL(&s_client_lock);
  if (!s_client.ready) {
    portEXIT_CRITICAL(&s_client_lock);
    return false;
  }
  // One owned copy: newer updates replace a fix still waiting for dispatch.
  s_client.fix = *fix;
  s_client.pending = true;
  bool wakeup = !s_client.wakeup_pending;
  s_client.wakeup_pending = true;
  portEXIT_CRITICAL(&s_client_lock);
  return !wakeup || schedule_location_send();
}

bool ble_client_is_connected(void) {
  portENTER_CRITICAL(&s_client_lock);
  bool connected = s_client.connected;
  portEXIT_CRITICAL(&s_client_lock);
  return connected;
}

bool ble_client_is_bonded(void) {
  portENTER_CRITICAL(&s_client_lock);
  bool bonded = s_client.bonded;
  portEXIT_CRITICAL(&s_client_lock);
  return bonded;
}

bool ble_client_is_accepting_location(void) {
  portENTER_CRITICAL(&s_client_lock);
  bool accepting = s_client.accepting;
  portEXIT_CRITICAL(&s_client_lock);
  return accepting;
}

bool ble_client_location_delivered(void) {
  int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&s_client_lock);
  bool delivered = s_client.accepting && s_client.last_accept_us != 0 &&
                   now - s_client.last_accept_us <= s_client.accept_window_us;
  portEXIT_CRITICAL(&s_client_lock);
  return delivered;
}

void ble_client_get_bond_count(int *count, int *max) {
  portENTER_CRITICAL(&s_client_lock);
  *count = s_client.bond_count;
  portEXIT_CRITICAL(&s_client_lock);
  *max = MYNEWT_VAL(BLE_STORE_MAX_BONDS);
}

static void forget_cameras_cb(struct ble_npl_event *event) {
  (void)event;
  atomic_store(&s_forget_pending, false);
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int num = load_bonded_peers(peers);
  // Not ble_gap_unpair(): it fails while scanning or advertising.
  for (int i = 0; i < num; ++i) {
    delete_peer_bond(&peers[i]);
  }
  // Forget peer keys left without a local record, too.
  for (int i = 0; num >= 0 && i < MYNEWT_VAL(BLE_STORE_MAX_BONDS); ++i) {
    struct ble_store_value_sec value;
    if (first_peer_key(&value) != 0 || !delete_peer_bond(&value.peer_addr)) {
      break;
    }
  }
  if (num >= 0) {
    ESP_LOGI(TAG, "Forgot paired devices: %d before, %d left", num,
             load_bonded_peers(peers));
  }
  // Stop sending locations while waiting for the disconnect.
  reconnect_camera_discovery();
}

bool ble_client_forget_cameras(void) {
  if (!s_forget_callout_initialized) {
    return false;
  }
  // Re-arming a queued callout can rebuild NimBLE's host queue from the
  // HTTP task on another core. Share the pending request until dequeued.
  if (atomic_exchange(&s_forget_pending, true)) {
    return true;
  }
  if (ble_npl_callout_reset(&s_forget_callout,
                            ble_npl_time_ms_to_ticks32(1)) != 0) {
    atomic_store(&s_forget_pending, false);
    return false;
  }
  return true;
}

// The camera link is gone, with or without a disconnect event.
static void camera_link_closed(void) {
  if (s_using_setup_interval) {
    // Lost during setup, possibly because of the short interval.
    current_camera()->default_conn_params = true;
    s_using_setup_interval = false;
  }
  if (s_dsc_retry_initialized) {
    ble_npl_callout_stop(&s_dsc_retry_callout);
  }
  memset(&s_handles, 0, sizeof(s_handles));
  s_handles.conn_handle = BLE_HS_CONN_HANDLE_NONE;
  s_disc_state = DISC_NONE;
  s_discovery_in_progress = false;
  s_discovery_generation++;
  s_discovery_reconnect_pending = false;
  s_dd21_in_progress = false;
  if (s_setup_retry_initialized) {
    ble_npl_callout_stop(&s_setup_retry_callout);
  }
  s_connecting_camera = false;
  s_location_enabled = false;
  s_loc_enable_in_flight = false;
  s_loc_enable_generation++;
  s_loc_write_in_flight = false;
  s_dd21_retry = 0;
  s_dd21_ready = false;
  s_dd21_pending = false;
  s_encrypted = false;
  s_notify_pending = false;
  s_remote_disc_started = false;
  s_dsc_pending_ff02 = false;
  s_dsc_in_progress = false;
  s_dsc_target = DSC_NONE;
  s_dsc_retry_count = 0;
  s_last_chr_interest = 0;
  s_last_security_attempt_us = 0;
  s_last_disc_attempt_us = 0;
  s_setup_deadline_us = 0;
  s_ff02_cccd_deferred = false;
  s_ff02_cccd_sent = false;
  s_bonded_camera = false;
  s_rebond_attempted = false;
  s_retried_disc_after_enc = false;
  memset(&s_location_state, 0, sizeof(s_location_state));
  publish_camera_status(true);
  ble_start_scan();
}

// An abandoned link prevents the camera from advertising again.
static void close_untracked_link(const struct ble_gap_conn_desc *desc) {
  if (desc->role != BLE_GAP_ROLE_MASTER) {
    return; // Only close links that AlphaLoc initiated.
  }
  ESP_LOGW(TAG, "Closing unexpected camera link");
  int rc = ble_gap_terminate(desc->conn_handle, BLE_ERR_REM_USER_CONN_TERM);
  if (rc != 0 && rc != BLE_HS_EALREADY) {
    ESP_LOGW(TAG, "Closing unexpected link failed: %d", rc);
  }
}

// The Service Changed handle varies by camera. On handles other than DD01
// and FF02, recognize the full attribute range in notifications or indications.
static void handle_service_change(const struct os_mbuf *om) {
  static const uint8_t all_handles[] = {0x01, 0x00, 0xFF, 0xFF};
  uint8_t value[sizeof(all_handles)];
  uint16_t len;
  if (s_discovery_reconnect_pending ||
      ble_hs_mbuf_to_flat(om, value, sizeof(value), &len) != 0 ||
      len != sizeof(value) || memcmp(value, all_handles, sizeof(value)) != 0) {
    return;
  }
  seen_device_t *dev = current_camera();
  if (dev->service_changes >= SERVICE_CHANGE_RECONNECTS_MAX) {
    VLOGW("Ignoring repeated GATT service change");
    return;
  }
  dev->service_changes++;
  ESP_LOGW(TAG, "Camera reported GATT service change");
  reconnect_camera_discovery();
}

int ble_client_gap_event_cb(struct ble_gap_event *event, void *arg) {
  (void)arg;
  if (!client_active()) {
    return 0;
  }
  switch (event->type) {
  case BLE_GAP_EVENT_DISC: {
    // Both types are nonconnectable. A scan response can still supply the
    // name missing from a connectable advertisement.
    if (event->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_IND ||
        event->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND) {
      return 0;
    }
    struct ble_hs_adv_fields fields;
    if (ble_hs_adv_parse_fields(&fields, event->disc.data,
                                event->disc.length_data) != 0) {
      return 0;
    }
    if (!should_connect_camera(&event->disc, &fields)) {
      return 0;
    }
    int rc = ble_gap_disc_cancel();
    if (rc != 0) {
      VLOGW("Scan cancel failed: %d", rc);
    }
    s_connecting_camera = true;
    s_connect_idle_checks = 0;
    s_camera_addr = event->disc.addr;
    const struct ble_gap_conn_params *params =
        current_camera()->default_conn_params ? NULL : &s_setup_conn_params;
    rc = ble_gap_connect(s_own_addr_type, &event->disc.addr,
                         CAMERA_CONNECT_TIMEOUT_MS, params,
                         ble_client_gap_event_cb, NULL);
    if (rc != 0) {
      ESP_LOGW(TAG, "Connect start failed: %d", rc);
      // The controller can reject parameters before any connect event.
      if (rc == BLE_HS_EINVAL || rc == BLE_HS_ENOTSUP) {
        current_camera()->default_conn_params = true;
      }
      s_connecting_camera = false;
      ble_start_scan();
      return 0;
    }
    // Time each accepted attempt separately, even for rapid retries.
    s_connect_active_since_us = 0;
    VLOGI("Connecting to Sony camera");
    return 0;
  }
  case BLE_GAP_EVENT_DISC_COMPLETE:
    if (!s_connecting_camera &&
        s_handles.conn_handle == BLE_HS_CONN_HANDLE_NONE) {
      start_scan_round();
    }
    return 0;
  case BLE_GAP_EVENT_CONNECT: {
    if (event->connect.status == 0) {
      if (s_connecting_camera) {
        s_handles.conn_handle = event->connect.conn_handle;
        s_using_setup_interval = !current_camera()->default_conn_params;
        publish_camera_status(true);
        ESP_LOGI(TAG, "Connected to camera");
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(s_handles.conn_handle, &desc) == 0) {
          VLOGI("Connection interval %u x 1.25 ms", desc.conn_itvl);
          if (peer_is_bonded(&desc.peer_ota_addr)) {
            ESP_LOGI(TAG, "Existing bond found; skipping pairing");
          }
        }
        VLOGI("Start security");
        start_security();
        s_connecting_camera = false;
        schedule_camera_setup_retry();
      } else {
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
          close_untracked_link(&desc);
        }
      }
    } else {
      ESP_LOGW(TAG, "Connect failed: %d", event->connect.status);
      // A timeout can simply mean that the camera went away.
      if (s_connecting_camera && event->connect.status != BLE_HS_ETIMEOUT) {
        current_camera()->default_conn_params = true;
      }
      ignore_unpaired_camera(NULL);
      s_connecting_camera = false;
      ble_start_scan();
    }
    return 0;
  }
  case BLE_GAP_EVENT_DISCONNECT: {
    if (event->disconnect.conn.conn_handle == s_handles.conn_handle) {
      ESP_LOGI(TAG, "Camera disconnected");
      ignore_unpaired_camera(&event->disconnect.conn.peer_id_addr);
      camera_link_closed();
    } else if (s_connecting_camera) {
      // NimBLE reports CONNECT only after its initial exchange. A link lost
      // before that ends here with a handle that was never stored.
      ESP_LOGW(TAG, "Camera link lost while connecting: %d",
               event->disconnect.reason);
      current_camera()->default_conn_params = true;
      ignore_unpaired_camera(&event->disconnect.conn.peer_id_addr);
      s_connecting_camera = false;
      ble_start_scan();
    } else {
      ESP_LOGI(TAG, "Untracked link closed");
    }
    return 0;
  }
  case BLE_GAP_EVENT_NOTIFY_RX: {
    if (event->notify_rx.conn_handle != s_handles.conn_handle ||
        !event->notify_rx.attr_handle || !event->notify_rx.om) {
      return 0;
    }
#if ALPHALOC_VERBOSE
    ESP_LOGI(TAG, "Notify rx handle=%u len=%u indication=%u",
             event->notify_rx.attr_handle, (unsigned)event->notify_rx.om->om_len,
             (unsigned)event->notify_rx.indication);
    ESP_LOG_BUFFER_HEX(TAG, event->notify_rx.om->om_data,
                       event->notify_rx.om->om_len);
#endif
    if (event->notify_rx.attr_handle == s_handles.chr_dd01) {
      handle_dd01_notification(event->notify_rx.om);
    } else if (event->notify_rx.attr_handle == s_handles.chr_ff02) {
      uint8_t focus_msg[] = {0x02, 0x3F, 0x20};
      if (event->notify_rx.om->om_len == sizeof(focus_msg) &&
          memcmp(event->notify_rx.om->om_data, focus_msg, sizeof(focus_msg)) ==
              0) {
        ESP_LOGI(TAG, "Focus acquired notification");
        run_focus_callback();
      }
    } else {
      handle_service_change(event->notify_rx.om);
    }
    return 0;
  }
  case BLE_GAP_EVENT_REPEAT_PAIRING: {
    if (!atomic_load(&s_pairing_window)) {
      ESP_LOGW(TAG, "Repeat pairing refused; pairing window closed");
      return BLE_GAP_REPEAT_PAIRING_IGNORE;
    }
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) != 0 ||
        !delete_camera_bond(&desc)) {
      return BLE_GAP_REPEAT_PAIRING_IGNORE;
    }
    ESP_LOGW(TAG, "Repeat pairing requested; deleted existing bond");
    return BLE_GAP_REPEAT_PAIRING_RETRY;
  }
  case BLE_GAP_EVENT_ENC_CHANGE: {
    if (event->enc_change.conn_handle != s_handles.conn_handle ||
        s_discovery_reconnect_pending) {
      return 0;
    }
    struct ble_gap_conn_desc desc;
    int rc = ble_gap_conn_find(event->enc_change.conn_handle, &desc);
    s_encrypted = event->enc_change.status == 0 && rc == 0 &&
                  desc.sec_state.encrypted;
    if (!s_encrypted) {
      ESP_LOGW(TAG, "Link not encrypted: status=%d lookup=%d",
               event->enc_change.status, rc);
      schedule_camera_setup_retry();
    }
    if (!s_encrypted && !s_rebond_attempted &&
        enc_failure_needs_rebond(event->enc_change.status) &&
        pairing_allowed() && !current_camera()->pairing_closed) {
      if (rc == 0) {
        // Avoid repeated bond deletion and immediate pairing loops.
        s_rebond_attempted = true;
        if (delete_camera_bond(&desc)) {
          ESP_LOGW(TAG, "Retrying pairing after missing or invalid camera key");
          start_security();
        } else {
          drop_unencrypted_camera(false);
        }
      } else {
        ESP_LOGW(TAG, "Camera connection lookup failed: %d", rc);
      }
    } else if (!s_encrypted && has_bonded_peer()) {
      // Keep the bond when pairing is unavailable. A key error alone does
      // not prove that the camera at this address has lost its key.
      drop_unencrypted_camera(enc_failure_is_link_loss(event->enc_change.status));
    }
    if (s_encrypted) {
      current_camera()->retried_link_loss = false;
      s_bonded_camera = desc.sec_state.bonded;
      if (ALPHALOC_VERBOSE && s_bonded_camera) {
        log_bond_kind(&desc.peer_id_addr);
      }
      refresh_bond_count(); // Pairing may have added a bond.
      if (!s_retried_disc_after_enc && s_disc_state == DISC_NONE &&
          s_handles.loc_svc_start == 0 && s_handles.rem_svc_start == 0) {
        s_retried_disc_after_enc = true;
        s_disc_state = DISC_NONE;
        s_remote_disc_started = false;
        s_last_disc_attempt_us = esp_timer_get_time();
        start_camera_discovery(s_handles.conn_handle);
      }
    } else {
      s_bonded_camera = false;
    }
    publish_camera_status(!s_encrypted);
    ESP_LOGI(TAG, "Encryption %s", s_encrypted ? "enabled" : "failed");
    if (s_encrypted && s_dd21_pending && s_handles.chr_dd21 != 0 &&
        !s_dd21_ready) {
      s_dd21_pending = false;
      start_dd21_read(s_handles.conn_handle);
    }
    if (s_encrypted && s_notify_pending && s_handles.cccd_ff02 != 0) {
      enable_notifications(s_handles.conn_handle);
    }
    return 0;
  }
  case BLE_GAP_EVENT_TERM_FAILURE:
    // The setup timer retries termination without moving its deadline.
    ESP_LOGW(TAG, "Disconnect failed: %d", event->term_failure.status);
    return 0;
  case BLE_GAP_EVENT_CONN_UPDATE_REQ:
  case BLE_GAP_EVENT_L2CAP_UPDATE_REQ:
    // Accept the camera's choice and leave it in place after setup.
    if (event->conn_update_req.conn_handle == s_handles.conn_handle) {
      s_using_setup_interval = false;
    }
    return 0;
  case BLE_GAP_EVENT_CONN_UPDATE: {
    if (event->conn_update.conn_handle != s_handles.conn_handle) {
      return 0;
    }
    if (event->conn_update.status != 0) {
      ESP_LOGW(TAG, "Connection update failed: %d", event->conn_update.status);
      return 0;
    }
#if ALPHALOC_VERBOSE
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(s_handles.conn_handle, &desc) == 0) {
      VLOGI("Connection interval updated to %u x 1.25 ms", desc.conn_itvl);
    }
#endif
    return 0;
  }
  default:
    return 0;
  }
}

static void start_scan_round(void) {
  app_config_t cfg;
  const ble_scan_mode_t *mode =
      config_get_snapshot(s_cfg, &cfg) ? ble_scan_mode(cfg.scan_pct) : NULL;
  if (!mode) {
    mode = ble_scan_mode(BLE_SCAN_DEFAULT_PCT);
  }
  struct ble_gap_disc_params params = {0};
  params.passive = 0;
  params.itvl = mode->interval;
  params.window = mode->window;
  params.filter_duplicates = 1;
  int rc = ble_gap_disc(s_own_addr_type, SCAN_ROUND_MS, &params,
                        ble_client_gap_event_cb, NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "BLE scan start failed: %d", rc);
  } else {
    s_scan_round_started_us = esp_timer_get_time();
    s_scan_failed_checks = 0;
  }
}

static void ble_start_scan(void) {
  s_search_started_us = esp_timer_get_time();
  ESP_LOGI(TAG, "BLE scanning");
  start_scan_round();
}

static void schedule_scan_check(void) {
  if (!s_scan_check_initialized) {
    return;
  }
  int rc = ble_npl_callout_reset(
      &s_scan_check_callout, ble_npl_time_ms_to_ticks32(SCAN_CHECK_INTERVAL_MS));
  if (rc != 0) {
    ESP_LOGW(TAG, "Scan check scheduling failed: %d", rc);
  }
}

// Request a watchdog restart so the configuration window stays closed.
static void restart_stuck(const char *what) {
  ESP_LOGE(TAG, "%s made no progress, restarting", what);
  s_restart_wanted = true;
}

static void scan_check_cb(struct ble_npl_event *event) {
  (void)event;
  if (!client_active()) {
    return;
  }
  schedule_scan_check();
  if (!ble_hs_synced()) {
    return; // The watchdog handles a controller that fails to sync.
  }
  int64_t now = esp_timer_get_time();
  bool connecting = ble_gap_conn_active();
  if (!connecting) {
    s_connect_active_since_us = 0;
  } else if (s_connect_active_since_us == 0) {
    s_connect_active_since_us = now;
  } else if (now - s_connect_active_since_us > CONNECT_STUCK_US) {
    restart_stuck("Connecting");
    return;
  }
  if (s_handles.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
    s_connect_idle_checks = 0;
    if (ble_gap_conn_find(s_handles.conn_handle, NULL) == BLE_HS_ENOTCONN) {
      ESP_LOGW(TAG, "Camera link gone without a disconnect");
      camera_link_closed();
    } else if (s_discovery_reconnect_pending &&
               now > s_disconnect_deadline_us) {
      restart_stuck("Disconnecting");
    }
    return;
  }
  if (connecting) {
    s_connect_idle_checks = 0;
    return;
  }
  if (ble_gap_disc_active()) {
    s_connect_idle_checks = 0;
    if (now - s_scan_round_started_us > SCAN_STUCK_US) {
      // NimBLE already retries stopping the round. Limit resets if it persists.
      ESP_LOGW(TAG, "Scan round did not end, resetting the BLE host");
      s_scan_round_started_us = now;
      ble_hs_sched_reset(BLE_HS_ECONTROLLER);
    }
    return;
  }
  if (s_connecting_camera &&
      ++s_connect_idle_checks < CONNECT_IDLE_CHECKS_MAX) {
    return;
  }
  ESP_LOGW(TAG, "No scan or camera connection active; restarting scan");
  if (s_connecting_camera) {
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find_by_addr(&s_camera_addr, &desc) == 0) {
      close_untracked_link(&desc);
    }
  }
  s_connect_idle_checks = 0;
  s_connecting_camera = false;
  ble_start_scan();
  if (!ble_gap_disc_active() &&
      ++s_scan_failed_checks >= SCAN_FAILED_CHECKS_MAX) {
    restart_stuck("Scanning");
  }
}

static void ble_on_sync(void) {
  s_host_restarts = 0;
  s_unsynced_since_us = 0;
  schedule_scan_check();
  refresh_bond_count();
  int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
  if (rc != 0) {
    ESP_LOGW(TAG, "Address type infer failed: %d", rc);
    return;
  }
  ble_start_scan();
}

// NimBLE can keep processing events while retrying controller sync forever.
static bool host_needs_restart(void) {
  if (ble_hs_synced()) {
    s_unsynced_since_us = 0;
    return false;
  }
  int64_t now = esp_timer_get_time();
  if (s_unsynced_since_us == 0) {
    s_unsynced_since_us = now;
    return false;
  }
  if (now - s_unsynced_since_us <= HOST_UNSYNCED_MAX_US) {
    return false;
  }
  uint32_t count = (s_host_restarts & 0xFFFF0000u) == HOST_RESTARTS_MAGIC
                       ? (s_host_restarts & 0xFFFFu)
                       : 0;
  if (count >= HOST_RESTARTS_MAX) {
    return false;
  }
  s_host_restarts = HOST_RESTARTS_MAGIC | (count + 1);
  return true;
}

// Restarts AlphaLoc if the host task no longer handles its events.
static void watchdog_cb(struct ble_npl_event *event) {
  (void)event;
  if (s_restart_wanted) {
    return;
  }
  if (host_needs_restart()) {
    // Let the watchdog expire so startup recognizes a fault reset.
    ESP_LOGE(TAG, "BLE controller does not answer, restarting");
    return;
  }
  esp_task_wdt_reset_user(s_watchdog_user);
  int rc = ble_npl_callout_reset(
      &s_watchdog_callout, ble_npl_time_ms_to_ticks32(WATCHDOG_INTERVAL_MS));
  if (rc != 0) {
    ESP_LOGE(TAG, "Watchdog scheduling failed: %d", rc);
  }
}

static void start_watchdog(void) {
  int rc = ble_npl_callout_init(&s_watchdog_callout,
                               nimble_port_get_dflt_eventq(), watchdog_cb, NULL);
  if (rc != 0) {
    ESP_LOGE(TAG, "Watchdog initialization failed: %d", rc);
    return;
  }
  esp_err_t err = esp_task_wdt_add_user("ble_host", &s_watchdog_user);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "BLE host is not watched: %s", esp_err_to_name(err));
    return;
  }
  watchdog_cb(NULL);
}

static void ble_host_task(void *param) {
  (void)param;
  start_watchdog();
  nimble_port_run();
  nimble_port_freertos_deinit();
}

bool ble_client_init(const app_config_t *cfg) {
  s_cfg = cfg;
  memset(&s_handles, 0, sizeof(s_handles));
  s_bonded_camera = false;
  s_rebond_attempted = false;
  s_handles.conn_handle = BLE_HS_CONN_HANDLE_NONE;
  s_disc_state = DISC_NONE;
  s_discovery_in_progress = false;
  s_discovery_generation++;
  s_discovery_reconnect_pending = false;
  s_dd21_in_progress = false;
  s_require_tz_dst = false;
  s_tz_off_min = cfg ? cfg->tz_offset_min : 0;
  s_dst_off_min = cfg ? cfg->dst_offset_min : 0;
  s_connecting_camera = false;
  s_using_setup_interval = false;
  s_connect_idle_checks = 0;
  s_connect_active_since_us = 0;
  s_disconnect_deadline_us = 0;
  s_scan_failed_checks = 0;
  s_scan_round_started_us = 0;
  s_restart_wanted = false;
  s_unsynced_since_us = 0;
  memset(s_seen_devices, 0, sizeof(s_seen_devices));
  atomic_store(&s_forget_pending, false);
  s_dd21_retry = 0;
  s_location_enabled = false;
  s_loc_enable_in_flight = false;
  s_loc_enable_generation++;
  s_loc_write_in_flight = false;
  s_dd21_ready = false;
  s_dd21_pending = false;
  s_encrypted = false;
  s_notify_pending = false;
  s_remote_disc_started = false;
  s_dsc_pending_ff02 = false;
  s_dsc_in_progress = false;
  s_last_loc_enable_attempt_us = 0;
  s_last_dd21_attempt_us = 0;
  s_dsc_target = DSC_NONE;
  s_dsc_retry_count = 0;
  s_last_chr_interest = 0;
  s_last_security_attempt_us = 0;
  s_last_disc_attempt_us = 0;
  s_setup_deadline_us = 0;
  s_ff02_cccd_deferred = false;
  s_ff02_cccd_sent = false;
  s_retried_disc_after_enc = false;
  memset(&s_location_state, 0, sizeof(s_location_state));
#if ALPHALOC_VERBOSE
  s_payload_logged = false;
#endif

  esp_err_t err = nimble_port_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Bluetooth setup failed: %s", esp_err_to_name(err));
    return false;
  }
  if (!s_location_callout_initialized) {
    int rc = ble_npl_callout_init(&s_location_callout,
                                 nimble_port_get_dflt_eventq(),
                                 location_send_cb, NULL);
    if (rc == 0) {
      s_location_callout_initialized = true;
    } else {
      ESP_LOGE(TAG, "Location send initialization failed: %d", rc);
    }
  }
  if (!s_setup_retry_initialized) {
    int rc = ble_npl_callout_init(&s_setup_retry_callout,
                                 nimble_port_get_dflt_eventq(),
                                 camera_setup_retry_cb, NULL);
    if (rc == 0) {
      s_setup_retry_initialized = true;
    } else {
      ESP_LOGE(TAG, "Camera setup retry initialization failed: %d", rc);
    }
  }
  if (!s_forget_callout_initialized) {
    int rc = ble_npl_callout_init(&s_forget_callout,
                                 nimble_port_get_dflt_eventq(),
                                 forget_cameras_cb, NULL);
    if (rc == 0) {
      s_forget_callout_initialized = true;
    } else {
      ESP_LOGE(TAG, "Forget cameras initialization failed: %d", rc);
    }
  }
  if (!s_scan_check_initialized) {
    int rc = ble_npl_callout_init(&s_scan_check_callout,
                                 nimble_port_get_dflt_eventq(), scan_check_cb,
                                 NULL);
    if (rc == 0) {
      s_scan_check_initialized = true;
    } else {
      ESP_LOGE(TAG, "Scan check initialization failed: %d", rc);
    }
  }
  portENTER_CRITICAL(&s_client_lock);
  s_client.active = true;
  s_client.pending = false;
  s_client.wakeup_pending = false;
  portEXIT_CRITICAL(&s_client_lock);
  publish_camera_status(true);
  ble_svc_gap_init();
  ble_svc_gatt_init();
  ble_store_config_init();

  ble_svc_gap_device_name_set("AlphaLoc");

  ble_hs_cfg.sync_cb = ble_on_sync;
  ble_hs_cfg.reset_cb = NULL;
  ble_hs_cfg.sm_bonding = 1;
  ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
  ble_hs_cfg.sm_mitm = 0;
  ble_hs_cfg.sm_sc = 1;
  ble_hs_cfg.sm_our_key_dist =
      BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
  ble_hs_cfg.sm_their_key_dist =
      BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

  if (!s_dsc_retry_initialized) {
    int rc = ble_npl_callout_init(&s_dsc_retry_callout,
                                 nimble_port_get_dflt_eventq(),
                                 dsc_retry_cb, NULL);
    if (rc == 0) {
      s_dsc_retry_initialized = true;
    } else {
      ESP_LOGW(TAG, "Descriptor retry initialization failed: %d", rc);
    }
  }

  nimble_port_freertos_init(ble_host_task);
  // Keep the host running even with a missing timer if retries are exhausted.
  return s_location_callout_initialized && s_setup_retry_initialized &&
         s_scan_check_initialized;
}

void ble_client_set_pairing_window(bool open) {
  atomic_store(&s_pairing_window, open);
}

void ble_client_set_focus_callback(ble_focus_cb_t cb, void *ctx) {
  portENTER_CRITICAL(&s_client_lock);
  s_focus_cb = cb;
  s_focus_ctx = ctx;
  portEXIT_CRITICAL(&s_client_lock);
}
