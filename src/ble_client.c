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
#include "prefix_list.h"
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

typedef enum {
  DSC_NONE = 0,
  DSC_FF02,
} dsc_target_t;

// One camera link. Belongs to the NimBLE host task after initialization, except
// for status, which s_client_lock protects.
typedef struct {
  ble_handles_t handles; // conn_handle is BLE_HS_CONN_HANDLE_NONE if unused.
  ble_addr_t addr;
  // Setup and security.
  struct ble_npl_callout setup_retry_callout;
  bool setup_retry_initialized;
  bool using_setup_interval;
  bool encrypted;
  bool bonded;
  bool rebond_attempted;
  bool retried_disc_after_enc;
  int64_t last_security_attempt_us;
  int64_t setup_deadline_us;
  int64_t disconnect_deadline_us;
  // Discovery.
  disc_state_t disc_state;
  bool discovery_in_progress;
  bool discovery_reconnect_pending;
  uint32_t discovery_generation;
  int64_t last_disc_attempt_us;
  int8_t last_chr_interest;
  bool remote_disc_started;
  struct ble_npl_callout dsc_retry_callout;
  bool dsc_retry_initialized;
  dsc_target_t dsc_target;
  uint8_t dsc_retry_count;
  bool dsc_in_progress;
  bool dsc_pending_ff02;
  bool ff02_cccd_deferred;
  bool ff02_cccd_sent;
  bool notify_pending;
  // Location.
  bool dd21_in_progress;
  bool dd21_pending;
  bool dd21_ready;
  uint8_t dd21_retry;
  int64_t last_dd21_attempt_us;
  bool require_tz_dst;
  bool location_enabled;
  bool loc_enable_in_flight;
  uint32_t loc_enable_generation;
  int64_t last_loc_enable_attempt_us;
  // Long writes share the camera's prepare queue, so only one location can be
  // outstanding, even across a change of linking state.
  bool loc_write_in_flight;
  uint32_t loc_write_generation;
  struct {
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
  } location_state;
  struct {
    bool connected;
    bool bonded;
    bool ready;
    bool accepting;
    bool pending; // s_client.fix waits to be sent.
    int64_t last_accept_us; // Last write the camera accepted, 0 for none.
  } status;
} camera_t;
static camera_t s_cameras[CAMERAS_MAX];
// The camera being connected, or NULL. NimBLE handles one attempt at a time.
static camera_t *s_connecting;

static uint8_t s_own_addr_type;
static const app_config_t *s_cfg;
static ble_focus_cb_t s_focus_cb;
static void *s_focus_ctx;
static int16_t s_tz_off_min;
static int16_t s_dst_off_min;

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

// With one camera connected, search for another at full rate only for a while
// after an encrypted link came up or ended. A camera that is switched off or
// keeps failing would otherwise drain the battery.
#define FAST_SEARCH_US (30LL * 1000000LL)
static int64_t s_link_changed_us;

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
// An unanswered MTU request blocks every later request on the same link.
#define MTU_ANSWER_TIMEOUT_US (5LL * 1000000LL)
// Disconnect and rescan if a camera link stays incomplete this long.
#define CAMERA_SETUP_TIMEOUT_US (60LL * 1000000LL)
#if ALPHALOC_VERBOSE
static bool s_payload_logged;
#endif
static atomic_bool s_pairing_window;

// The status/mailbox and focus callback pair are protected by this lock.
// Camera/GATT state belongs to the NimBLE host task after initialization.
static portMUX_TYPE s_client_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
  bool active;
  bool wakeup_pending;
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

static bool camera_linked(const camera_t *cam) {
  return cam->handles.conn_handle != BLE_HS_CONN_HANDLE_NONE;
}

static camera_t *camera_by_conn(uint16_t conn_handle) {
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    if (conn_handle != BLE_HS_CONN_HANDLE_NONE &&
        s_cameras[i].handles.conn_handle == conn_handle) {
      return &s_cameras[i];
    }
  }
  return NULL;
}

// Shared by all cameras, so that a late answer cannot match a request to
// another camera that got the same connection handle.
static uint32_t next_generation(void) {
  static uint32_t s_generation;
  return ++s_generation;
}

// Host-only: invalidate pending data whenever the connection or setup changes.
// Clearing the pending flag also handles reused connection/attribute handles.
static void publish_camera_status(camera_t *cam, bool invalidate_location) {
  portENTER_CRITICAL(&s_client_lock);
  cam->status.connected = s_client.active && camera_linked(cam);
  cam->status.bonded = cam->status.connected && cam->bonded;
  cam->status.ready =
      cam->status.connected && s_location_callout_initialized &&
      cam->encrypted && cam->location_enabled &&
      !cam->discovery_reconnect_pending && cam->handles.chr_dd11 != 0 &&
      (cam->handles.chr_dd21 == 0 || cam->dd21_ready);
  cam->status.accepting =
      cam->status.ready &&
      cam->location_state.write_failures < LOCATION_WRITE_FAILURES_MAX;
  if (!cam->status.ready) {
    cam->status.last_accept_us = 0;
  }
  if (invalidate_location) {
    cam->status.pending = false;
  }
  portEXIT_CRITICAL(&s_client_lock);
}

static void ble_start_scan(void);
static void start_scan_round(void);
static void schedule_dsc_retry(camera_t *cam);
static void try_start_ff02_dsc(camera_t *cam);
static void try_start_pending_dsc(camera_t *cam);
static void enable_location_updates(camera_t *cam);
static void subscribe_ff02(camera_t *cam);
static void retry_camera_setup(camera_t *cam);
static void schedule_camera_setup_retry(camera_t *cam);
static void reset_camera_setup_state(camera_t *cam);
static void camera_link_closed(camera_t *cam);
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

// Invalidate outstanding requests and forget the discovered services. Retrying
// on the same link must preserve encryption and the original setup deadline.
static void clear_discovery_state(camera_t *cam, uint16_t conn_handle) {
  if (cam->dsc_retry_initialized) {
    ble_npl_callout_stop(&cam->dsc_retry_callout);
  }
  cam->handles = (ble_handles_t){.conn_handle = conn_handle};
  cam->disc_state = DISC_NONE;
  cam->discovery_in_progress = false;
  cam->discovery_generation = next_generation();
  cam->dd21_in_progress = false;
  cam->location_enabled = false;
  cam->loc_enable_in_flight = false;
  cam->loc_enable_generation = next_generation();
  cam->loc_write_in_flight = false;
  cam->dd21_retry = 0;
  cam->dd21_ready = false;
  cam->dd21_pending = false;
  cam->notify_pending = false;
  cam->remote_disc_started = false;
  cam->dsc_pending_ff02 = false;
  cam->dsc_in_progress = false;
  cam->dsc_target = DSC_NONE;
  cam->dsc_retry_count = 0;
  cam->last_chr_interest = 0;
  cam->ff02_cccd_deferred = false;
  cam->ff02_cccd_sent = false;
  cam->retried_disc_after_enc = false;
  memset(&cam->location_state, 0, sizeof(cam->location_state));
  cam->last_disc_attempt_us = 0;
  cam->last_dd21_attempt_us = 0;
  cam->last_loc_enable_attempt_us = 0;
}

// At startup and after disconnect. Per-camera retry limits survive reconnects.
static void clear_link_state(camera_t *cam) {
  clear_discovery_state(cam, BLE_HS_CONN_HANDLE_NONE);
  cam->discovery_reconnect_pending = false;
  if (s_connecting == cam) {
    s_connecting = NULL;
  }
  cam->using_setup_interval = false;
  cam->encrypted = false;
  cam->last_security_attempt_us = 0;
  cam->setup_deadline_us = 0;
  cam->bonded = false;
  cam->rebond_attempted = false;
}

static void reset_camera_setup_state(camera_t *cam) {
  clear_discovery_state(cam, cam->handles.conn_handle);
  publish_camera_status(cam, true);
  schedule_camera_setup_retry(cam);
}

static void addr_to_str(const ble_addr_t *addr, char *out, size_t len) {
  snprintf(out, len, "%02X:%02X:%02X:%02X:%02X:%02X", addr->val[5],
           addr->val[4], addr->val[3], addr->val[2], addr->val[1],
           addr->val[0]);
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

static unsigned max_cameras(void) {
  app_config_t cfg;
  if (!config_get_snapshot(s_cfg, &cfg)) {
    cfg = *s_cfg;
    config_validate(&cfg);
  }
  return cfg.max_cameras;
}

static unsigned linked_cameras(void) {
  unsigned count = 0;
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    count += camera_linked(&s_cameras[i]);
  }
  return count;
}

// NULL if as many cameras are connected as the settings allow.
static camera_t *free_camera(void) {
  unsigned max = max_cameras();
  for (size_t i = 0; i < max && i < CAMERAS_MAX; ++i) {
    if (!camera_linked(&s_cameras[i])) {
      return &s_cameras[i];
    }
  }
  return NULL;
}

// Also true if the list of paired cameras is not available.
static bool paired_camera_missing(void) {
  int connected = 0;
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    connected += camera_linked(&s_cameras[i]) && s_cameras[i].bonded;
  }
  if (connected == 0) {
    return has_bonded_peer();
  }
  ble_addr_t peers[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int num = load_bonded_peers(peers);
  return num < 0 || num > connected;
}

static bool scan_wanted(void) {
  if (s_connecting != NULL || free_camera() == NULL) {
    return false;
  }
  return linked_cameras() == 0 || atomic_load(&s_pairing_window) ||
         paired_camera_missing();
}

static bool camera_addr_linked(const ble_addr_t *addr) {
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    // Resolved identity types 2/3 stand for the same address as 0/1.
    if (camera_linked(&s_cameras[i]) &&
        (s_cameras[i].addr.type & 1) == (addr->type & 1) &&
        memcmp(s_cameras[i].addr.val, addr->val, sizeof(addr->val)) == 0) {
      return true;
    }
  }
  return false;
}

// One camera at a time can pair. Otherwise a second one could use the free
// bond slot, or the exception for the first pairing, before the first is saved.
static bool camera_pairing(void) {
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    if (camera_linked(&s_cameras[i]) && !s_cameras[i].bonded) {
      return true;
    }
  }
  return false;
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
  if (!prefix_list_match(addr_str, cfg.camera_mac_prefix)) {
    VLOGI("ADV ignored: mac %s != %s", addr_str, cfg.camera_mac_prefix);
    return false;
  }
  if (camera_addr_linked(&desc->addr)) {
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
  if (camera_pairing()) {
    VLOGI("ADV deferred: %s waits until the other camera is paired", addr_str);
    return false;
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
    if (!prefix_list_match(dev->name, cfg.camera_name_prefix)) {
      VLOGI("ADV ignored: name does not match %s", cfg.camera_name_prefix);
      return false;
    }
  }
  if (now - s_search_started_us < PAIRED_HEAD_START_US &&
      paired_camera_missing()) {
    VLOGI("ADV deferred: looking for a paired camera before %s", addr_str);
    return false;
  }
  VLOGI("ADV matched Sony camera: %s", addr_str);
  return true;
}

// Leaves enough time to try another camera, and is short enough to try this one
// again while the pairing window is open.
#define IGNORE_CAMERA_US (15LL * 1000000LL)

// The entry of a camera that is connected or being connected.
static seen_device_t *seen_camera(const camera_t *cam) {
  seen_device_t *dev = remember_device(&cam->addr, esp_timer_get_time());
  dev->is_camera = true;
  return dev;
}

static void ignore_camera(camera_t *cam) {
  seen_camera(cam)->ignore_until_us = esp_timer_get_time() + IGNORE_CAMERA_US;
}

// Keeps a camera that does not pair from blocking the others.
static void ignore_unpaired_camera(camera_t *cam,
                                   const ble_addr_t *peer_id_addr) {
  if (cam->bonded || peer_is_bonded(&cam->addr) ||
      peer_is_bonded(peer_id_addr)) {
    return;
  }
  ignore_camera(cam);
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
static void start_all_char_discovery(camera_t *cam);

static bool begin_discovery(camera_t *cam, disc_state_t state) {
  if (!client_active() || !camera_linked(cam) ||
      cam->discovery_reconnect_pending || cam->discovery_in_progress ||
      cam->dsc_in_progress) {
    return false;
  }
  cam->discovery_generation = next_generation();
  cam->disc_state = state;
  cam->discovery_in_progress = state != DISC_REM_DSC;
  cam->dsc_in_progress = state == DISC_REM_DSC;
  return true;
}

// A broken link fails its procedures with BLE_HS_ENOTCONN before the app sees
// the disconnect. A procedure started then would outlive the link and, when it
// times out, end a new link that got the same handle.
static bool discovery_callback_current(const camera_t *cam,
                                       const struct ble_gatt_error *error,
                                       void *arg) {
  return error->status != BLE_HS_ENOTCONN && cam != NULL && client_active() &&
         !cam->discovery_reconnect_pending &&
         (cam->discovery_in_progress || cam->dsc_in_progress) &&
         (uintptr_t)arg == cam->discovery_generation;
}

static void finish_discovery(camera_t *cam) {
  cam->discovery_in_progress = false;
  cam->dsc_in_progress = false;
}

static void reconnect_camera_discovery(camera_t *cam) {
  if (!camera_linked(cam)) {
    return;
  }
  if (!cam->discovery_reconnect_pending) {
    cam->discovery_reconnect_pending = true;
    cam->disconnect_deadline_us = esp_timer_get_time() + DISCONNECT_STUCK_US;
    cam->discovery_generation = next_generation();
    cam->location_enabled = false;
    cam->loc_enable_in_flight = false;
    cam->loc_enable_generation = next_generation();
    cam->loc_write_in_flight = false;
    publish_camera_status(cam, true);
    if (cam->dsc_retry_initialized) {
      ble_npl_callout_stop(&cam->dsc_retry_callout);
    }
  }
  // Keep discovery blocked until DISCONNECT; old procedures may still be live.
  cam->last_disc_attempt_us = esp_timer_get_time();
  int rc =
      ble_gap_terminate(cam->handles.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
  if (rc == BLE_HS_ENOTCONN) {
    ESP_LOGW(TAG, "Camera link already gone");
    camera_link_closed(cam);
    return;
  }
  if (rc != 0 && rc != BLE_HS_EALREADY) {
    ESP_LOGW(TAG, "Camera discovery reconnect failed: %d", rc);
  }
  schedule_camera_setup_retry(cam);
}

static bool enc_failure_is_link_loss(int status) {
  return status == BLE_HS_ENOTCONN ||
         status == BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_REM_USER_CONN_TERM) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_CONN_TERM_LOCAL) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_LMP_LL_RSP_TMO) ||
         status == BLE_HS_HCI_ERR(BLE_ERR_CONN_ESTABLISHMENT);
}

static void drop_unencrypted_camera(camera_t *cam, bool link_lost) {
  // A broken link says nothing about the key. Limit immediate retries so a
  // camera that keeps dropping cannot block other cameras.
  seen_device_t *dev = seen_camera(cam);
  if (link_lost && !dev->retried_link_loss) {
    dev->retried_link_loss = true;
  } else {
    ignore_camera(cam);
  }
  reconnect_camera_discovery(cam);
}

// Encrypts the link with the stored key. Without one, this pairs.
static void start_security(camera_t *cam) {
  cam->last_security_attempt_us = esp_timer_get_time();
  struct ble_gap_conn_desc desc;
  int rc = ble_gap_conn_find(cam->handles.conn_handle, &desc);
  if (rc == 0) {
    enum peer_bond bond = peer_bond_status(&desc.peer_id_addr);
    if (bond == BOND_ERROR) {
      drop_unencrypted_camera(cam, false);
      return;
    }
    if (bond != BOND_READY && !pairing_allowed()) {
      ESP_LOGW(TAG, "Camera is not paired and the pairing window is closed");
      drop_unencrypted_camera(cam, false);
      return;
    }
    // The NVS store persists new records only when the record count changes.
    // Remove just this incomplete identity before pairing again.
    if (bond == BOND_INCOMPLETE && !delete_peer_bond(&desc.peer_id_addr)) {
      drop_unencrypted_camera(cam, false);
      return;
    }
    rc = ble_gap_security_initiate(cam->handles.conn_handle);
    if (rc == BLE_HS_ENOTSUP) {
      // NimBLE can still refuse pairing if its peer key store is full.
      ESP_LOGW(TAG, "Security start unsupported, dropping camera");
      drop_unencrypted_camera(cam, false);
      return;
    }
  }
  if (rc != 0) {
    ESP_LOGW(TAG, "Security start failed: %d", rc);
  }
}

static int discovery_started(camera_t *cam, int rc) {
  if (rc != 0) {
    finish_discovery(cam);
    ESP_LOGW(TAG, "Discovery start failed: %d", rc);
  }
  return rc;
}

static void start_location_service_discovery(camera_t *cam) {
  if (!begin_discovery(cam, DISC_LOC_SVC)) {
    return;
  }
  ble_uuid128_t svc_uuid;
  make_sony_uuid(0xDD00, 0xDD00, &svc_uuid);
  int rc =
      ble_gattc_disc_svc_by_uuid(cam->handles.conn_handle, &svc_uuid.u,
                                 gatt_disc_svc_cb,
                                (void *)(uintptr_t)cam->discovery_generation);
  discovery_started(cam, rc);
}

static void mtu_exchange_timed_out(camera_t *cam) {
  ESP_LOGW(TAG, "MTU exchange timed out; reconnecting without it");
  seen_camera(cam)->mtu_unanswered = true;
  reconnect_camera_discovery(cam);
}

static int mtu_exchanged_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error, uint16_t mtu,
                            void *arg) {
  camera_t *cam = camera_by_conn(conn_handle);
  if (!discovery_callback_current(cam, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    mtu_exchange_timed_out(cam);
    return 0;
  }
  if (error->status == 0) {
    ESP_LOGI(TAG, "MTU %u", mtu);
  } else {
    ESP_LOGW(TAG, "MTU exchange failed: %d", error->status);
  }
  finish_discovery(cam);
  start_location_service_discovery(cam);
  return 0;
}

// Asks for a larger MTU, so that a location fits in one write, then starts
// discovery. Without it, locations are sent as long writes.
static void start_camera_discovery(camera_t *cam) {
  if (seen_camera(cam)->mtu_unanswered) {
    start_location_service_discovery(cam);
    return;
  }
  if (!begin_discovery(cam, DISC_MTU)) {
    return;
  }
  int rc = ble_gattc_exchange_mtu(cam->handles.conn_handle, mtu_exchanged_cb,
                                  (void *)(uintptr_t)cam->discovery_generation);
  if (rc != 0) {
    // BLE_HS_EALREADY: the camera has already asked.
    VLOGI("MTU exchange not started: %d", rc);
    finish_discovery(cam);
    start_location_service_discovery(cam);
  }
}

static bool start_remote_service_discovery(camera_t *cam) {
  if (!begin_discovery(cam, DISC_REM_SVC)) {
    return false;
  }
  ble_uuid128_t svc_uuid;
  make_sony_uuid(0xFF00, 0xFF00, &svc_uuid);
  VLOGI("Starting remote service discovery");
  int rc =
      ble_gattc_disc_svc_by_uuid(cam->handles.conn_handle, &svc_uuid.u,
                                 gatt_disc_svc_cb,
                                (void *)(uintptr_t)cam->discovery_generation);
  return discovery_started(cam, rc) == 0;
}

static int start_char_discovery(camera_t *cam, uint16_t start, uint16_t end,
                                disc_state_t state) {
  if (!begin_discovery(cam, state)) {
    return 0;
  }
  return discovery_started(cam, ble_gattc_disc_all_chrs(
      cam->handles.conn_handle, start, end, gatt_disc_chrs_cb,
      (void *)(uintptr_t)cam->discovery_generation));
}

static void start_all_char_discovery(camera_t *cam) {
  start_char_discovery(cam, 1, 0xFFFF, DISC_ALL_CHR);
}

// Retry failed starts, but stop if the camera has no remote service.
static void discover_remote_service(camera_t *cam) {
  if (cam->remote_disc_started ||
      cam->location_state.remote_attempts >= SUBSCRIBE_ATTEMPTS_MAX ||
      cam->discovery_in_progress || cam->dsc_in_progress ||
      cam->discovery_reconnect_pending) {
    return;
  }
  cam->location_state.remote_attempts++;
  if (cam->handles.rem_svc_start != 0) {
    cam->remote_disc_started =
        start_char_discovery(cam, cam->handles.rem_svc_start,
                             cam->handles.rem_svc_end, DISC_REM_CHR) == 0;
  } else {
    cam->remote_disc_started = start_remote_service_discovery(cam);
  }
}

static int start_all_service_discovery(camera_t *cam) {
  if (!begin_discovery(cam, DISC_ALL_SVC)) {
    return 0;
  }
  return discovery_started(cam, ble_gattc_disc_all_svcs(
      cam->handles.conn_handle, gatt_disc_all_svc_cb,
      (void *)(uintptr_t)cam->discovery_generation));
}

static void start_dd21_read(camera_t *cam) {
  if (cam->dd21_in_progress || cam->discovery_reconnect_pending) {
    return;
  }
  cam->last_dd21_attempt_us = esp_timer_get_time();
  int rc = ble_gattc_read(cam->handles.conn_handle, cam->handles.chr_dd21,
                          dd21_read_cb, NULL);
  cam->dd21_in_progress = (rc == 0);
  if (rc != 0) {
    ESP_LOGW(TAG, "DD21 read start failed: %d", rc);
  }
}

static int dd21_read_cb(uint16_t conn_handle,
                        const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg) {
  (void)arg;
  camera_t *cam = camera_by_conn(conn_handle);
  if (!client_active() || cam == NULL || cam->discovery_reconnect_pending ||
      error->status == BLE_HS_ENOTCONN) {
    return 0;
  }
  cam->dd21_in_progress = false;
  if (error->status != 0 || attr == NULL || attr->om == NULL) {
    ESP_LOGW(TAG, "DD21 read failed: %d", error->status);
    if (cam->dd21_retry < 2 && cam->handles.chr_dd21 != 0) {
      cam->dd21_retry++;
      start_dd21_read(cam);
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
  cam->require_tz_dst = len < 5 || (buf[4] & 0x02) != 0;
  cam->dd21_ready = true;
  ESP_LOGI(TAG, "DD21 flag byte=0x%02X require_tz_dst=%d", buf[4],
           cam->require_tz_dst);
  enable_location_updates(cam);
  return 0;
}

static void enable_notifications(camera_t *cam) {
  if (cam->handles.cccd_ff02 == 0) {
    ESP_LOGW(TAG, "CCCD handle not found");
    return;
  }
  if (!cam->encrypted) {
    cam->notify_pending = true;
    VLOGI("Deferring notifications until encryption");
    return;
  }
  if (cam->location_state.ff02_attempts >= SUBSCRIBE_ATTEMPTS_MAX) {
    return;
  }
  cam->location_state.ff02_attempts++;
  uint8_t val_le[2] = {0x01, 0x00};
  int rc = ble_gattc_write_flat(cam->handles.conn_handle,
                                cam->handles.cccd_ff02, val_le,
                                sizeof(val_le), cccd_write_cb, NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "FF02 CCCD write start failed: %d", rc);
    return;
  }
  ESP_LOGI(TAG, "Subscribing to FF02 notifications");
  cam->ff02_cccd_sent = true;
  cam->notify_pending = false;
}

static int cccd_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  (void)arg;
  camera_t *cam = camera_by_conn(conn_handle);
  if (!client_active() || cam == NULL) {
    return 0;
  }
  if (error->status != 0) {
    cam->ff02_cccd_sent = false;
    ESP_LOGW(TAG, "FF02 CCCD write failed: %d", error->status);
    return 0;
  }
  ESP_LOGI(TAG, "FF02 CCCD write ok");
#if ALPHALOC_VERBOSE
  int rc = ble_gattc_read(conn_handle, cam->handles.cccd_ff02, cccd_read_cb,
                          NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "FF02 CCCD read start failed: %d", rc);
  }
#endif
  return 0;
}

#if ALPHALOC_VERBOSE
static int cccd_read_cb(uint16_t conn_handle,
                        const struct ble_gatt_error *error,
                        struct ble_gatt_attr *attr, void *arg) {
  (void)conn_handle;
  (void)arg;
  if (error->status != 0 || attr == NULL || attr->om == NULL) {
    ESP_LOGW(TAG, "FF02 CCCD read failed: %d", error->status);
    return 0;
  }
  uint8_t buf[2] = {0};
  int rc = ble_hs_mbuf_to_flat(attr->om, buf, sizeof(buf), NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "FF02 CCCD read decode failed: %d", rc);
    return 0;
  }
  uint16_t val = (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
  ESP_LOGI(TAG, "FF02 CCCD value=0x%04X", val);
  return 0;
}
#endif

static void try_start_ff02_dsc(camera_t *cam) {
  if (!camera_linked(cam)) {
    return;
  }
  if (cam->handles.chr_ff02 == 0 || cam->handles.cccd_ff02 != 0) {
    return;
  }
  if (cam->dsc_in_progress || cam->discovery_in_progress ||
      cam->discovery_reconnect_pending) {
    cam->dsc_pending_ff02 = true;
    return;
  }
  if (!cam->encrypted) {
    cam->dsc_pending_ff02 = true;
    schedule_dsc_retry(cam);
    return;
  }
  uint16_t end = cam->handles.end_ff02      ? cam->handles.end_ff02
                 : cam->handles.rem_svc_end ? cam->handles.rem_svc_end
                                            : 0xFFFF;
  if (end <= cam->handles.chr_ff02) {
    cam->dsc_pending_ff02 = false;
    ESP_LOGW(TAG, "FF02 has no descriptor range");
    return;
  }
  if (!begin_discovery(cam, DISC_REM_DSC)) {
    return;
  }
  cam->dsc_target = DSC_FF02;
  int rc = ble_gattc_disc_all_dscs(cam->handles.conn_handle,
                                   cam->handles.chr_ff02, end, gatt_disc_dsc_cb,
                                   (void *)(uintptr_t)cam->discovery_generation);
  if (rc == 0) {
    cam->dsc_pending_ff02 = false;
    return;
  }
  finish_discovery(cam);
  cam->dsc_target = DSC_NONE;
  cam->dsc_pending_ff02 = true;
  ESP_LOGW(TAG, "Descriptor discovery start failed: %d", rc);
  schedule_dsc_retry(cam);
}

static void try_start_pending_dsc(camera_t *cam) {
  if (cam->dsc_in_progress) {
    return;
  }
  if (cam->dsc_pending_ff02) {
    try_start_ff02_dsc(cam);
  }
}

static void dsc_retry_cb(struct ble_npl_event *event) {
  camera_t *cam = ble_npl_event_get_arg(event);
  if (!client_active() || cam->discovery_reconnect_pending ||
      !camera_linked(cam) ||
      !cam->dsc_pending_ff02 || cam->dsc_in_progress) {
    return;
  }
  if (!cam->encrypted || cam->discovery_in_progress) {
    schedule_dsc_retry(cam);
    return;
  }
  if (cam->dsc_retry_count >= 4) {
    cam->dsc_pending_ff02 = false;
    ESP_LOGW(TAG, "FF02 descriptor discovery retries exhausted");
    return;
  }
  cam->dsc_retry_count++;
  try_start_pending_dsc(cam);
}

static void schedule_dsc_retry(camera_t *cam) {
  if (!cam->dsc_retry_initialized || !client_active() ||
      cam->discovery_reconnect_pending ||
      !camera_linked(cam)) {
    return;
  }
  int rc = ble_npl_callout_reset(&cam->dsc_retry_callout,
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
static void suspend_location(camera_t *cam, bool refused) {
  cam->location_enabled = false;
  // Late DD30/DD31 replies must not override a newer link-off notification.
  cam->loc_enable_in_flight = false;
  cam->loc_enable_generation = next_generation();
  cam->location_state.refused = refused;
  cam->location_state.writes_rejected = !refused;
  cam->last_loc_enable_attempt_us = esp_timer_get_time();
  publish_camera_status(cam, true);
  schedule_camera_setup_retry(cam);
}

// Once per link, even if location linking is toggled or GPS has no fix.
static void restore_conn_interval(camera_t *cam) {
  if (!cam->using_setup_interval) {
    return;
  }
  cam->using_setup_interval = false;
  const struct ble_gap_upd_params params = {
      .itvl_min = BLE_GAP_INITIAL_CONN_ITVL_MIN,
      .itvl_max = BLE_GAP_INITIAL_CONN_ITVL_MAX,
      .latency = BLE_GAP_INITIAL_CONN_LATENCY,
      .supervision_timeout = BLE_GAP_INITIAL_SUPERVISION_TIMEOUT,
      .min_ce_len = BLE_GAP_INITIAL_CONN_MIN_CE_LEN,
      .max_ce_len = BLE_GAP_INITIAL_CONN_MAX_CE_LEN,
  };
  int rc = ble_gap_update_params(cam->handles.conn_handle, &params);
  if (rc != 0) {
    ESP_LOGW(TAG, "Connection interval update failed: %d", rc);
  }
}

static void location_enable_failed(camera_t *cam, const char *label,
                                   int status) {
  cam->loc_enable_in_flight = false;
  cam->last_loc_enable_attempt_us = esp_timer_get_time();
  cam->location_state.refused = location_refused(status);
  ESP_LOGW(TAG, "%s write failed: status=%d encrypted=%d%s", label, status,
           cam->encrypted,
           cam->location_state.refused
               ? "; location linking is off or used by another device"
               : "");
  if (cam->location_state.refused) {
    // The camera can stay connected indefinitely with linking off.
    restore_conn_interval(cam);
  }
}

static void location_updates_enabled(camera_t *cam) {
  cam->loc_enable_in_flight = false;
  cam->location_state.refused = false;
  // Count anew: rejections before enabling say nothing about the next write.
  cam->location_state.write_failures = 0;
  cam->location_state.write_started = false;
  cam->location_enabled = true;
  publish_camera_status(cam, false);
  ESP_LOGI(TAG, "Location updates enabled");
  // Don't wait for the next publisher tick: photos taken right after power-on
  // should already be tagged.
  run_focus_callback();
  restore_conn_interval(cam);
}

static int dd31_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  camera_t *cam = camera_by_conn(conn_handle);
  if (!client_active() || cam == NULL || !cam->loc_enable_in_flight ||
      (uintptr_t)arg != cam->loc_enable_generation) {
    return 0;
  }
  if (error->status != 0 || !cam->encrypted) {
    location_enable_failed(cam, "DD31", error->status);
    return 0;
  }
  location_updates_enabled(cam);
  return 0;
}

static int dd30_write_cb(uint16_t conn_handle,
                         const struct ble_gatt_error *error,
                         struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  camera_t *cam = camera_by_conn(conn_handle);
  if (!client_active() || cam == NULL || !cam->loc_enable_in_flight ||
      (uintptr_t)arg != cam->loc_enable_generation) {
    return 0;
  }
  if (error->status != 0 || !cam->encrypted) {
    location_enable_failed(cam, "DD30", error->status);
    return 0;
  }
  uint8_t on = 0x01;
  ESP_LOGI(TAG, "Enabling location updates");
  int rc = ble_gattc_write_flat(conn_handle, cam->handles.chr_dd31, &on,
                                sizeof(on), dd31_write_cb, arg);
  if (rc != 0) {
    cam->loc_enable_in_flight = false;
    cam->last_loc_enable_attempt_us = esp_timer_get_time();
    ESP_LOGW(TAG, "DD31 write start failed: %d", rc);
  }
  return 0;
}

// Older camera firmware has neither DD30 nor DD31 and takes locations without
// them. Trust that only after a complete listing without errors.
static bool location_lock_absent(camera_t *cam) {
  return cam->handles.loc_chrs_complete && cam->handles.chr_dd30 == 0 &&
         cam->handles.chr_dd31 == 0;
}

// Without DD21, the camera cannot say whether it wants the time offsets.
static bool location_flags_absent(camera_t *cam) {
  return cam->handles.loc_chrs_complete && cam->handles.chr_dd21 == 0;
}

static void enable_location_updates(camera_t *cam) {
  if (!camera_linked(cam) || cam->loc_enable_in_flight ||
      cam->discovery_reconnect_pending || cam->location_enabled ||
      cam->discovery_in_progress || cam->dsc_in_progress ||
      cam->dsc_pending_ff02) {
    return;
  }
  if (cam->handles.chr_dd21 != 0) {
    if (!cam->encrypted) {
      cam->dd21_pending = true;
      VLOGI("Deferring DD21 read until encryption");
    } else if (!cam->dd21_ready) {
      cam->dd21_pending = false;
      start_dd21_read(cam);
    }
  } else if (location_flags_absent(cam) && !cam->dd21_ready) {
    ESP_LOGI(TAG, "Camera has no DD21; sending the time offsets");
    cam->require_tz_dst = true;
    cam->dd21_ready = true;
  }
  if (!cam->encrypted || !cam->dd21_ready) {
    VLOGI("Deferring DD30/DD31 writes until encrypted and DD21 read");
    return;
  }
  if (location_lock_absent(cam)) {
    ESP_LOGI(TAG, "Camera has no DD30/DD31; skipping unlock");
    cam->loc_enable_generation = next_generation();
    location_updates_enabled(cam);
    return;
  }
  if (cam->handles.chr_dd30 == 0 || cam->handles.chr_dd31 == 0) {
    return;
  }
  cam->last_loc_enable_attempt_us = esp_timer_get_time();
  cam->loc_enable_in_flight = true;
  cam->loc_enable_generation = next_generation();
  uint8_t on = 0x01;
  ESP_LOGI(TAG, "Unlocking location");
  int rc = ble_gattc_write_flat(
      cam->handles.conn_handle, cam->handles.chr_dd30, &on, sizeof(on),
      dd30_write_cb,
      (void *)(uintptr_t)cam->loc_enable_generation);
  if (rc != 0) {
    cam->loc_enable_in_flight = false;
    ESP_LOGW(TAG, "DD30 write start failed: %d", rc);
  }
}

static bool location_characteristics_discovered(camera_t *cam) {
  return cam->handles.chr_dd11 != 0 &&
         (cam->handles.chr_dd21 != 0 || location_flags_absent(cam)) &&
         ((cam->handles.chr_dd30 != 0 && cam->handles.chr_dd31 != 0) ||
          location_lock_absent(cam));
}

static void retry_camera_setup(camera_t *cam) {
  if (!camera_linked(cam)) {
    return;
  }

  int64_t now = esp_timer_get_time();
  if (cam->discovery_reconnect_pending) {
    if (now - cam->last_disc_attempt_us > 3000000) {
      reconnect_camera_discovery(cam);
    }
    return;
  }
  if (!cam->encrypted) {
    if (now - cam->last_security_attempt_us <= 3000000) {
      return;
    }
    ESP_LOGI(TAG, "Retrying BLE security");
    start_security(cam);
    return;
  }

  if (cam->discovery_in_progress && cam->disc_state == DISC_MTU &&
      now - cam->last_disc_attempt_us > MTU_ANSWER_TIMEOUT_US) {
    mtu_exchange_timed_out(cam);
    return;
  }

  if (cam->discovery_in_progress || cam->dsc_in_progress ||
      cam->dsc_pending_ff02 || cam->dd21_in_progress ||
      cam->loc_enable_in_flight) {
    return;
  }

  if (!location_characteristics_discovered(cam)) {
    if (now - cam->last_disc_attempt_us <= 3000000) {
      return;
    }
    reset_camera_setup_state(cam);
    cam->last_disc_attempt_us = now;
    ESP_LOGI(TAG, "Retrying camera service discovery");
    start_location_service_discovery(cam);
    return;
  }

  if (!cam->dd21_ready) {
    if (now - cam->last_dd21_attempt_us <= 3000000) {
      return;
    }
    ESP_LOGI(TAG, "Retrying DD21 read");
    start_dd21_read(cam);
    return;
  }

  int64_t retry_us = cam->location_state.refused ? LOCATION_REFUSED_RETRY_US
                                                 : LOCATION_RETRY_US;
  if (!cam->location_enabled &&
      now - cam->last_loc_enable_attempt_us > retry_us) {
    cam->last_loc_enable_attempt_us = now;
    ESP_LOGI(TAG, "Retrying location enable");
    enable_location_updates(cam);
  }
}

static void schedule_camera_setup_retry(camera_t *cam) {
  if (!cam->setup_retry_initialized || !client_active() ||
      !camera_linked(cam)) {
    return;
  }
  int rc = ble_npl_callout_reset(&cam->setup_retry_callout,
                                ble_npl_time_ms_to_ticks32(1000));
  if (rc != 0) {
    ESP_LOGW(TAG, "Camera setup retry scheduling failed: %d", rc);
  }
}

static void camera_setup_retry_cb(struct ble_npl_event *event) {
  camera_t *cam = ble_npl_event_get_arg(event);
  if (!client_active()) {
    return;
  }
  // Without a usable fix after re-enabling, the camera has nothing to accept.
  // Sample before retrying: cameras without DD30/DD31 enable synchronously
  // and their first write is queued for the next host event.
  bool idle = cam->location_enabled && !cam->location_state.write_started;
  retry_camera_setup(cam);
  if (!camera_linked(cam)) {
    return; // The retry found the link gone. Do not start a new deadline.
  }
  if (cam->encrypted && cam->location_enabled && cam->dd21_ready &&
      location_characteristics_discovered(cam) && !cam->discovery_in_progress &&
      !cam->dsc_in_progress && !cam->dsc_pending_ff02 &&
      (!cam->location_state.writes_rejected || idle)) {
    cam->setup_deadline_us = 0;
    return;
  }
  // The camera works but does not want locations now. Reconnecting would not
  // help, so keep the link and wait.
  if (cam->location_state.refused) {
    cam->setup_deadline_us = 0;
    schedule_camera_setup_retry(cam);
    return;
  }
  // Without a deadline a camera that never pairs or lacks the location
  // service would hold the link forever and block scanning for others.
  int64_t now = esp_timer_get_time();
  if (cam->setup_deadline_us == 0) {
    cam->setup_deadline_us = now + CAMERA_SETUP_TIMEOUT_US;
  } else if (now > cam->setup_deadline_us &&
             !cam->discovery_reconnect_pending) {
    ESP_LOGW(TAG, "Camera setup timed out; disconnecting");
    reconnect_camera_discovery(cam);
  }
  schedule_camera_setup_retry(cam);
}

static int gatt_disc_svc_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            const struct ble_gatt_svc *svc, void *arg) {
  camera_t *cam = camera_by_conn(conn_handle);
  if (!discovery_callback_current(cam, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Service discovery timed out; reconnecting");
    reconnect_camera_discovery(cam);
    return 0;
  }
  if (error->status != 0) {
    finish_discovery(cam);
  }
  if (error->status == 0 && svc != NULL) {
    if (cam->disc_state == DISC_LOC_SVC) {
      if (cam->handles.loc_svc_start == 0) {
        cam->handles.loc_svc_start = svc->start_handle;
        cam->handles.loc_svc_end = svc->end_handle;
        VLOGI("Location service found: start=%u end=%u", svc->start_handle,
              svc->end_handle);
      }
    } else if (cam->disc_state == DISC_REM_SVC) {
      if (cam->handles.rem_svc_start == 0) {
        cam->handles.rem_svc_start = svc->start_handle;
        cam->handles.rem_svc_end = svc->end_handle;
        VLOGI("Remote service found: start=%u end=%u", svc->start_handle,
              svc->end_handle);
      }
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (cam->disc_state == DISC_LOC_SVC && cam->handles.loc_svc_start != 0) {
      return start_char_discovery(cam, cam->handles.loc_svc_start,
                                  cam->handles.loc_svc_end, DISC_LOC_CHR);
    }
    if (cam->disc_state == DISC_LOC_SVC && cam->handles.loc_svc_start == 0) {
      VLOGI("Location service not found by UUID, falling back to all services");
      return start_all_service_discovery(cam);
    }
    if (cam->disc_state == DISC_REM_SVC && cam->handles.rem_svc_start != 0) {
      return start_char_discovery(cam, cam->handles.rem_svc_start,
                                  cam->handles.rem_svc_end, DISC_REM_CHR);
    }
    if (cam->disc_state == DISC_REM_SVC && cam->handles.rem_svc_start == 0) {
      VLOGI("Remote service not found by UUID, falling back to all services");
      return start_all_service_discovery(cam);
    }
  }
  if (error->status != BLE_HS_EDONE) {
    if (cam->disc_state == DISC_LOC_SVC && cam->handles.loc_svc_start != 0) {
      ESP_LOGW(TAG, "Location service discovery ended with %d; continuing",
               error->status);
      return start_char_discovery(cam, cam->handles.loc_svc_start,
                                  cam->handles.loc_svc_end, DISC_LOC_CHR);
    }
    if (cam->disc_state == DISC_REM_SVC && cam->handles.rem_svc_start != 0) {
      ESP_LOGW(TAG, "Remote service discovery ended with %d; continuing",
               error->status);
      return start_char_discovery(cam, cam->handles.rem_svc_start,
                                  cam->handles.rem_svc_end, DISC_REM_CHR);
    }
    if (cam->disc_state == DISC_LOC_SVC) {
      ESP_LOGW(TAG,
               "Location service discovery failed with %d; scanning all services",
               error->status);
      return start_all_service_discovery(cam);
    }
    if (cam->disc_state == DISC_REM_SVC) {
      ESP_LOGW(TAG,
               "Remote service discovery failed with %d; scanning all services",
               error->status);
      return start_all_service_discovery(cam);
    }
    VLOGW("Service discovery error=%d state=%d", error->status,
          cam->disc_state);
  }
  return error->status;
}

static int gatt_disc_all_svc_cb(uint16_t conn_handle,
                                const struct ble_gatt_error *error,
                                const struct ble_gatt_svc *svc, void *arg) {
  camera_t *cam = camera_by_conn(conn_handle);
  if (!discovery_callback_current(cam, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Full service discovery timed out; reconnecting");
    reconnect_camera_discovery(cam);
    return 0;
  }
  if (error->status != 0) {
    finish_discovery(cam);
  }
  if (error->status == 0 && svc != NULL) {
    if ((uuid_matches(&svc->uuid, 0xDD00, 0xDD00) ||
         uuid16_matches(&svc->uuid, 0xDD00)) &&
        cam->handles.loc_svc_start == 0) {
      cam->handles.loc_svc_start = svc->start_handle;
      cam->handles.loc_svc_end = svc->end_handle;
      VLOGI("Location service found in all-svc: start=%u end=%u",
            svc->start_handle, svc->end_handle);
    } else if ((uuid_matches(&svc->uuid, 0xFF00, 0xFF00) ||
                uuid16_matches(&svc->uuid, 0xFF00)) &&
               cam->handles.rem_svc_start == 0) {
      cam->handles.rem_svc_start = svc->start_handle;
      cam->handles.rem_svc_end = svc->end_handle;
      VLOGI("Remote service found in all-svc: start=%u end=%u",
            svc->start_handle, svc->end_handle);
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (cam->handles.loc_svc_start != 0 && cam->handles.chr_dd11 == 0) {
      return start_char_discovery(cam, cam->handles.loc_svc_start,
                                  cam->handles.loc_svc_end, DISC_LOC_CHR);
    }
    if (cam->handles.rem_svc_start != 0) {
      return start_char_discovery(cam, cam->handles.rem_svc_start,
                                  cam->handles.rem_svc_end, DISC_REM_CHR);
    }
    if (cam->handles.chr_dd11 != 0) {
      // The full characteristic scan only looks for location characteristics.
      ESP_LOGI(TAG, "Remote service not found; no focus notifications");
      return 0;
    }
    ESP_LOGW(TAG,
             "Sony services not found in all-svc scan; scanning all characteristics");
    start_all_char_discovery(cam);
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
  camera_t *cam = camera_by_conn(conn_handle);
  if (!discovery_callback_current(cam, error, arg)) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Characteristic discovery timed out; reconnecting");
    reconnect_camera_discovery(cam);
    return 0;
  }
  if (error->status != 0) {
    finish_discovery(cam);
  }
  if (error->status == 0 && chr != NULL) {
    if (cam->last_chr_interest == 1 && cam->handles.end_ff02 == 0 &&
        chr->def_handle > 0) {
      cam->handles.end_ff02 = (uint16_t)(chr->def_handle - 1);
      cam->last_chr_interest = 0;
    }
    if (cam->handles.chr_dd01 != 0 && cam->handles.end_dd01 == 0 &&
        chr->def_handle > cam->handles.chr_dd01) {
      cam->handles.end_dd01 = (uint16_t)(chr->def_handle - 1);
    }
    if (cam->disc_state == DISC_LOC_CHR || cam->disc_state == DISC_ALL_CHR) {
      if (uuid_matches(&chr->uuid, 0xDD01, 0xDD00) ||
          uuid16_matches(&chr->uuid, 0xDD01)) {
        cam->handles.chr_dd01 = chr->val_handle;
        VLOGI("Found DD01 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD11, 0xDD00) ||
          uuid16_matches(&chr->uuid, 0xDD11)) {
        cam->handles.chr_dd11 = chr->val_handle;
        VLOGI("Found DD11 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD21, 0xDD00) ||
                 uuid16_matches(&chr->uuid, 0xDD21)) {
        cam->handles.chr_dd21 = chr->val_handle;
        VLOGI("Found DD21 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD30, 0xDD00) ||
                 uuid16_matches(&chr->uuid, 0xDD30)) {
        cam->handles.chr_dd30 = chr->val_handle;
        VLOGI("Found DD30 handle=%u", chr->val_handle);
      } else if (uuid_matches(&chr->uuid, 0xDD31, 0xDD00) ||
                 uuid16_matches(&chr->uuid, 0xDD31)) {
        cam->handles.chr_dd31 = chr->val_handle;
        VLOGI("Found DD31 handle=%u", chr->val_handle);
      }
    } else if (cam->disc_state == DISC_REM_CHR) {
      if (uuid_matches(&chr->uuid, 0xFF02, 0xFF00) ||
          uuid16_matches(&chr->uuid, 0xFF02)) {
        cam->handles.chr_ff02 = chr->val_handle;
        VLOGI("Found FF02 handle=%u props=0x%02X (remote svc)", chr->val_handle,
              chr->properties);
        cam->last_chr_interest = 1;
      }
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    if (cam->last_chr_interest == 1 && cam->handles.end_ff02 == 0) {
      cam->handles.end_ff02 =
          cam->handles.rem_svc_end ? cam->handles.rem_svc_end : 0xFFFF;
    }
    cam->last_chr_interest = 0;
    if (cam->disc_state == DISC_LOC_CHR || cam->disc_state == DISC_ALL_CHR) {
      cam->handles.loc_chrs_complete = true;
    }
    if (cam->disc_state == DISC_LOC_CHR && cam->handles.chr_dd11 == 0) {
      VLOGI("DD11 not found in service range, scanning all characteristics");
      start_all_char_discovery(cam);
      return 0;
    }
    if (cam->disc_state == DISC_LOC_CHR || cam->disc_state == DISC_ALL_CHR) {
      if (cam->handles.chr_dd11 == 0) {
        ESP_LOGW(TAG, "DD11 not found in full characteristic scan");
      }
      // Remote discovery follows the first accepted location.
      enable_location_updates(cam);
      return 0;
    }
    if (cam->disc_state == DISC_REM_CHR) {
      if (cam->handles.chr_ff02 != 0) {
        try_start_ff02_dsc(cam);
        return 0;
      }
      ESP_LOGW(TAG, "FF02 not found in remote service");
    }
  }
  if (error->status != BLE_HS_EDONE) {
    VLOGW("Characteristic discovery error=%d state=%d", error->status,
          cam->disc_state);
  }
  return error->status;
}

static int gatt_disc_dsc_cb(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            uint16_t chr_val_handle,
                            const struct ble_gatt_dsc *dsc, void *arg) {
  camera_t *cam = camera_by_conn(conn_handle);
  if (!discovery_callback_current(cam, error, arg) ||
      chr_val_handle != cam->handles.chr_ff02 ||
      cam->dsc_target != DSC_FF02 || !cam->dsc_in_progress) {
    return 0;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "FF02 descriptor discovery timed out; reconnecting");
    reconnect_camera_discovery(cam);
    return 0;
  }
  if (error->status == 0 && dsc != NULL) {
    if (dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
        dsc->uuid.u16.value == BLE_GATT_DSC_CLT_CFG_UUID16) {
      if (chr_val_handle == cam->handles.chr_ff02) {
        cam->handles.cccd_ff02 = dsc->handle;
        VLOGI("Found FF02 CCCD handle=%u", dsc->handle);
      }
    }
    return 0;
  }

  if (error->status == BLE_HS_EDONE) {
    finish_discovery(cam);
    cam->dsc_target = DSC_NONE;
    cam->dsc_pending_ff02 = false;
    cam->ff02_cccd_deferred = cam->handles.cccd_ff02 != 0;
    if (!cam->ff02_cccd_deferred) {
      ESP_LOGW(TAG, "FF02 CCCD not found; notifications unavailable");
    }
    subscribe_ff02(cam);
  } else if (error->status != 0) {
    ESP_LOGW(TAG, "FF02 descriptor discovery failed: %d", error->status);
    finish_discovery(cam);
    cam->dsc_target = DSC_NONE;
    cam->handles.cccd_ff02 = 0;
    cam->dsc_pending_ff02 = true;
    schedule_dsc_retry(cam);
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
  camera_t *cam = camera_by_conn(conn_handle);
  if (!client_active() || cam == NULL ||
      chr_val_handle != cam->handles.chr_dd01) {
    return 0;
  }
  if (error->status == 0 && dsc != NULL) {
    if (dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
        dsc->uuid.u16.value == BLE_GATT_DSC_CLT_CFG_UUID16) {
      cam->handles.cccd_dd01 = dsc->handle;
    }
    return 0;
  }
  if (error->status != BLE_HS_EDONE || cam->handles.cccd_dd01 == 0) {
    ESP_LOGW(TAG, "DD01 CCCD not found: %d", error->status);
    return 0;
  }
  uint8_t val_le[2] = {0x01, 0x00};
  int rc = ble_gattc_write_flat(conn_handle, cam->handles.cccd_dd01, val_le,
                                sizeof(val_le), dd01_cccd_write_cb, NULL);
  if (rc != 0) {
    ESP_LOGW(TAG, "DD01 CCCD write start failed: %d", rc);
  }
  return 0;
}

// DD01 reports location linking being switched on or off on the camera.
static void subscribe_dd01(camera_t *cam) {
  if (cam->location_state.dd01_started || cam->handles.chr_dd01 == 0 ||
      cam->location_state.dd01_attempts >= SUBSCRIBE_ATTEMPTS_MAX ||
      cam->discovery_in_progress || cam->dsc_in_progress) {
    return;
  }
  uint16_t end = cam->handles.end_dd01 ? cam->handles.end_dd01
                                    : cam->handles.loc_svc_end;
  if (end <= cam->handles.chr_dd01) {
    cam->location_state.dd01_started = true;
    ESP_LOGW(TAG, "DD01 has no descriptor range");
    return;
  }
  cam->location_state.dd01_attempts++;
  int rc = ble_gattc_disc_all_dscs(cam->handles.conn_handle,
                                   cam->handles.chr_dd01, end, dd01_dsc_cb,
                                   NULL);
  cam->location_state.dd01_started = rc == 0;
  if (rc != 0) {
    ESP_LOGW(TAG, "DD01 descriptor discovery start failed: %d", rc);
  }
}

// Called after FF02 discovery and on subsequent accepted locations.
static void subscribe_ff02(camera_t *cam) {
  // Written only by this task.
  if (cam->status.last_accept_us == 0) {
    return;
  }
  if (cam->ff02_cccd_deferred && !cam->ff02_cccd_sent && cam->encrypted &&
      cam->handles.cccd_ff02 != 0) {
    enable_notifications(cam);
  }
}

static void handle_dd01_notification(camera_t *cam, const struct os_mbuf *om) {
  static const uint8_t prefix[] = {0x03, 0x01, 0x02};
  if (om->om_len != sizeof(prefix) + 1 ||
      memcmp(om->om_data, prefix, sizeof(prefix)) != 0) {
    return;
  }
  if (om->om_data[3] == 0x00) {
    ESP_LOGW(TAG, "Location linking switched off on the camera");
    suspend_location(cam, true);
  } else if (om->om_data[3] == 0x01) {
    ESP_LOGI(TAG, "Location linking switched on on the camera");
    enable_location_updates(cam);
  }
}

// A direct queue put could block the host task if its queue is full.
// The caller claims the wakeup under s_client_lock before arming the timer.
static bool schedule_location_send(void) {
  int rc = ble_npl_callout_reset(&s_location_callout,
                                ble_npl_time_ms_to_ticks32(1));
  if (rc != 0) {
    portENTER_CRITICAL(&s_client_lock);
    for (size_t i = 0; i < CAMERAS_MAX; ++i) {
      s_cameras[i].status.pending = false;
    }
    s_client.wakeup_pending = false;
    portEXIT_CRITICAL(&s_client_lock);
    ESP_LOGW(TAG, "Location send scheduling failed: %d", rc);
    return false;
  }
  return true;
}

static void location_write_result(camera_t *cam,
                                  const struct ble_gatt_error *error) {
  if (error->status == 0) {
    VLOGI("Location accepted");
    seen_camera(cam)->service_changes = 0;
    portENTER_CRITICAL(&s_client_lock);
    cam->status.last_accept_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_client_lock);
    cam->location_state.writes_rejected = false;
    if (cam->location_state.write_failures != 0) {
      ESP_LOGI(TAG, "Camera accepts locations again");
      cam->location_state.write_failures = 0;
      publish_camera_status(cam, false);
    }
    subscribe_dd01(cam);
    discover_remote_service(cam);
    subscribe_ff02(cam);
    return;
  }
  bool refused = location_refused(error->status);
  if (refused) {
    cam->location_state.write_failures = LOCATION_WRITE_FAILURES_MAX;
  } else if (cam->location_state.write_failures < LOCATION_WRITE_FAILURES_MAX) {
    cam->location_state.write_failures++;
  }
  if (error->status == BLE_HS_ETIMEOUT) {
    ESP_LOGW(TAG, "Camera did not answer the location write: failures=%u",
             cam->location_state.write_failures);
  } else {
    ESP_LOGW(TAG, "Camera rejected location: status=%d failures=%u",
             error->status, cam->location_state.write_failures);
  }
  if (cam->location_state.write_failures >= LOCATION_WRITE_FAILURES_MAX) {
    suspend_location(cam, refused);
  }
}

static int location_write_cb(uint16_t conn_handle,
                             const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr, void *arg) {
  (void)attr;
  camera_t *cam = camera_by_conn(conn_handle);
  if (cam == NULL || !cam->loc_write_in_flight ||
      (uintptr_t)arg != cam->loc_write_generation) {
    return 0;
  }
  // An old enable's answer still releases its write, but cannot change the
  // current link status. A refusal clears the mailbox before we check it.
  if (client_active() && cam->location_enabled &&
      cam->loc_write_generation == cam->loc_enable_generation &&
      error->status != BLE_HS_ENOTCONN) {
    location_write_result(cam, error);
  }
  cam->loc_write_in_flight = false;
  if (error->status == BLE_HS_ENOTCONN) {
    return 0;
  }
  portENTER_CRITICAL(&s_client_lock);
  bool wakeup = cam->status.pending && !s_client.wakeup_pending;
  if (wakeup) {
    s_client.wakeup_pending = true;
  }
  portEXIT_CRITICAL(&s_client_lock);
  if (wakeup) {
    schedule_location_send();
  }
  return 0;
}

static void location_start_failed(camera_t *cam, int rc) {
  ESP_LOGW(TAG, "Location write start failed: %d", rc);
  if (rc == BLE_HS_ENOTCONN) {
    return; // The disconnect event will clear the link.
  }
  if (++cam->location_state.start_failures >= LOCATION_START_FAILURES_MAX) {
    ESP_LOGW(TAG, "Location writes cannot be started, reconnecting");
    reconnect_camera_discovery(cam);
  }
}

static bool send_location_on_host(camera_t *cam, const gps_fix_t *fix) {
  if (!client_active() || !cam->encrypted || cam->discovery_reconnect_pending) {
    return false;
  }
  if (!camera_linked(cam)) {
    VLOGW("Skip location send: no connection");
    return false;
  }
  if (!cam->location_enabled) {
    VLOGW("Skip location send: location updates not enabled");
    return false;
  }
  if (cam->handles.chr_dd21 != 0 && !cam->dd21_ready) {
    VLOGW("Skip location send: DD21 not ready");
    return false;
  }
  if (cam->handles.chr_dd11 == 0) {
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
  if (!location_payload_build(&current, cam->require_tz_dst, tz_off_min,
                              dst_off_min, payload, &payload_len)) {
    ESP_LOGW(TAG, "Location payload unavailable");
    return false;
  }
  uint16_t mtu = ble_att_mtu(cam->handles.conn_handle);
  uint16_t max_payload = mtu > 3 ? (uint16_t)(mtu - 3) : 0;
  int rc = 0;
  if (!client_active()) {
    return false;
  }
  if (payload_len > max_payload) {
    struct os_mbuf *om = ble_hs_mbuf_from_flat(payload, (uint16_t)payload_len);
    if (om == NULL) {
      location_start_failed(cam, BLE_HS_ENOMEM);
      return false;
    }
    rc = ble_gattc_write_long(cam->handles.conn_handle, cam->handles.chr_dd11,
                              0, om, location_write_cb,
                              (void *)(uintptr_t)cam->loc_enable_generation);
  } else {
    rc = ble_gattc_write_flat(cam->handles.conn_handle, cam->handles.chr_dd11,
                              payload, payload_len, location_write_cb,
                              (void *)(uintptr_t)cam->loc_enable_generation);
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
    location_start_failed(cam, rc);
    return false;
  }
  cam->location_state.start_failures = 0;
  cam->location_state.write_started = true;
  cam->loc_write_generation = cam->loc_enable_generation;
  cam->loc_write_in_flight = true;
  return true;
}

static void location_send_cb(struct ble_npl_event *event) {
  (void)event;
  bool send[CAMERAS_MAX];
  portENTER_CRITICAL(&s_client_lock);
  gps_fix_t fix = s_client.fix;
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    camera_t *cam = &s_cameras[i];
    bool pending =
        s_client.active && cam->status.ready && cam->status.pending;
    send[i] = pending && !cam->loc_write_in_flight;
    // Keep only the newest fix while the previous write awaits its answer.
    cam->status.pending = pending && cam->loc_write_in_flight;
  }
  s_client.wakeup_pending = false;
  portEXIT_CRITICAL(&s_client_lock);
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    if (send[i]) {
      send_location_on_host(&s_cameras[i], &fix);
    }
  }
}

bool ble_client_send_location(const gps_fix_t *fix) {
  if (!fix || !fix->valid) {
    return false;
  }
  bool ready = false;
  portENTER_CRITICAL(&s_client_lock);
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    if (s_cameras[i].status.ready) {
      s_cameras[i].status.pending = true;
      ready = true;
    }
  }
  if (!ready) {
    portEXIT_CRITICAL(&s_client_lock);
    return false;
  }
  // One owned copy: newer updates replace a fix still waiting for dispatch.
  s_client.fix = *fix;
  bool wakeup = !s_client.wakeup_pending;
  s_client.wakeup_pending = true;
  portEXIT_CRITICAL(&s_client_lock);
  return !wakeup || schedule_location_send();
}

ble_camera_status_t ble_client_camera_status(unsigned camera) {
  if (camera >= CAMERAS_MAX) {
    return BLE_CAMERA_OFF;
  }
  int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&s_client_lock);
  const camera_t *cam = &s_cameras[camera];
  ble_camera_status_t status;
  if (!cam->status.connected) {
    status = BLE_CAMERA_OFF;
  } else if (!cam->status.bonded) {
    status = BLE_CAMERA_PAIR;
  } else if (!cam->status.accepting) {
    status = BLE_CAMERA_WAIT;
  } else if (cam->status.last_accept_us == 0 ||
             now - cam->status.last_accept_us > s_client.accept_window_us) {
    status = BLE_CAMERA_IDLE;
  } else {
    status = BLE_CAMERA_OK;
  }
  portEXIT_CRITICAL(&s_client_lock);
  return status;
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
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    reconnect_camera_discovery(&s_cameras[i]);
  }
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
static void camera_link_closed(camera_t *cam) {
  if (cam->using_setup_interval) {
    // Lost during setup, possibly because of the short interval.
    seen_camera(cam)->default_conn_params = true;
  }
  if (cam->bonded) {
    s_link_changed_us = esp_timer_get_time();
  }
  clear_link_state(cam);
  if (cam->setup_retry_initialized) {
    ble_npl_callout_stop(&cam->setup_retry_callout);
  }
  publish_camera_status(cam, true);
  ble_start_scan();
}

// Starts searching again after an attempt that did not lead to a link.
static void connect_attempt_failed(camera_t *cam,
                                   const ble_addr_t *peer_id_addr) {
  s_connecting = NULL;
  if (linked_cameras() > 0) {
    // Attempts listen all the time, at the expense of the connected camera.
    ignore_camera(cam);
  } else {
    ignore_unpaired_camera(cam, peer_id_addr);
  }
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
static void handle_service_change(camera_t *cam, const struct os_mbuf *om) {
  static const uint8_t all_handles[] = {0x01, 0x00, 0xFF, 0xFF};
  uint8_t value[sizeof(all_handles)];
  uint16_t len;
  if (cam->discovery_reconnect_pending ||
      ble_hs_mbuf_to_flat(om, value, sizeof(value), &len) != 0 ||
      len != sizeof(value) || memcmp(value, all_handles, sizeof(value)) != 0) {
    return;
  }
  seen_device_t *dev = seen_camera(cam);
  if (dev->service_changes >= SERVICE_CHANGE_RECONNECTS_MAX) {
    VLOGW("Ignoring repeated GATT service change");
    return;
  }
  dev->service_changes++;
  ESP_LOGW(TAG, "Camera reported GATT service change");
  reconnect_camera_discovery(cam);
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
    camera_t *cam = free_camera();
    if (cam == NULL || s_connecting != NULL ||
        !should_connect_camera(&event->disc, &fields)) {
      return 0;
    }
    int rc = ble_gap_disc_cancel();
    if (rc != 0) {
      VLOGW("Scan cancel failed: %d", rc);
    }
    s_connecting = cam;
    s_connect_idle_checks = 0;
    cam->addr = event->disc.addr;
    const struct ble_gap_conn_params *params =
        seen_camera(cam)->default_conn_params ? NULL : &s_setup_conn_params;
    rc = ble_gap_connect(s_own_addr_type, &event->disc.addr,
                         CAMERA_CONNECT_TIMEOUT_MS, params,
                         ble_client_gap_event_cb, NULL);
    if (rc != 0) {
      ESP_LOGW(TAG, "Connect start failed: %d", rc);
      // The controller can reject parameters before any connect event.
      if (rc == BLE_HS_EINVAL || rc == BLE_HS_ENOTSUP) {
        seen_camera(cam)->default_conn_params = true;
      }
      s_connecting = NULL;
      if (linked_cameras() > 0) {
        ignore_camera(cam);
      }
      ble_start_scan();
      return 0;
    }
    // Time each accepted attempt separately, even for rapid retries.
    s_connect_active_since_us = 0;
    VLOGI("Connecting to Sony camera");
    return 0;
  }
  case BLE_GAP_EVENT_DISC_COMPLETE:
    if (scan_wanted()) {
      start_scan_round();
    }
    return 0;
  case BLE_GAP_EVENT_CONNECT: {
    camera_t *cam = s_connecting;
    if (event->connect.status == 0) {
      struct ble_gap_conn_desc desc;
      bool found = ble_gap_conn_find(event->connect.conn_handle, &desc) == 0;
      if (cam == NULL) {
        if (found) {
          close_untracked_link(&desc);
        }
        return 0;
      }
      s_connecting = NULL;
      cam->handles.conn_handle = event->connect.conn_handle;
      cam->using_setup_interval = !seen_camera(cam)->default_conn_params;
      publish_camera_status(cam, true);
      ESP_LOGI(TAG, "Connected to camera");
      if (found) {
        VLOGI("Connection interval %u x 1.25 ms", desc.conn_itvl);
        if (peer_is_bonded(&desc.peer_ota_addr)) {
          ESP_LOGI(TAG, "Existing bond found; skipping pairing");
        }
      }
      VLOGI("Start security");
      start_security(cam);
      schedule_camera_setup_retry(cam);
      ble_start_scan(); // For another camera, if the settings allow one.
    } else {
      ESP_LOGW(TAG, "Connect failed: %d", event->connect.status);
      if (cam == NULL) {
        ble_start_scan();
        return 0;
      }
      // A timeout can simply mean that the camera went away.
      if (event->connect.status != BLE_HS_ETIMEOUT) {
        seen_camera(cam)->default_conn_params = true;
      }
      connect_attempt_failed(cam, NULL);
    }
    return 0;
  }
  case BLE_GAP_EVENT_DISCONNECT: {
    camera_t *cam = camera_by_conn(event->disconnect.conn.conn_handle);
    if (cam != NULL) {
      ESP_LOGI(TAG, "Camera disconnected");
      ignore_unpaired_camera(cam, &event->disconnect.conn.peer_id_addr);
      camera_link_closed(cam);
    } else if (s_connecting != NULL) {
      // NimBLE reports CONNECT only after its initial exchange. A link lost
      // before that ends here with a handle that was never stored.
      ESP_LOGW(TAG, "Camera link lost while connecting: %d",
               event->disconnect.reason);
      seen_camera(s_connecting)->default_conn_params = true;
      connect_attempt_failed(s_connecting,
                             &event->disconnect.conn.peer_id_addr);
    } else {
      ESP_LOGI(TAG, "Untracked link closed");
    }
    return 0;
  }
  case BLE_GAP_EVENT_NOTIFY_RX: {
    camera_t *cam = camera_by_conn(event->notify_rx.conn_handle);
    if (cam == NULL || !event->notify_rx.attr_handle || !event->notify_rx.om) {
      return 0;
    }
#if ALPHALOC_VERBOSE
    ESP_LOGI(TAG, "Notify rx handle=%u len=%u indication=%u",
             event->notify_rx.attr_handle, (unsigned)event->notify_rx.om->om_len,
             (unsigned)event->notify_rx.indication);
    ESP_LOG_BUFFER_HEX(TAG, event->notify_rx.om->om_data,
                       event->notify_rx.om->om_len);
#endif
    if (event->notify_rx.attr_handle == cam->handles.chr_dd01) {
      handle_dd01_notification(cam, event->notify_rx.om);
    } else if (event->notify_rx.attr_handle == cam->handles.chr_ff02) {
      uint8_t focus_msg[] = {0x02, 0x3F, 0x20};
      if (event->notify_rx.om->om_len == sizeof(focus_msg) &&
          memcmp(event->notify_rx.om->om_data, focus_msg, sizeof(focus_msg)) ==
              0) {
        ESP_LOGI(TAG, "Focus acquired notification");
        run_focus_callback();
      }
    } else {
      handle_service_change(cam, event->notify_rx.om);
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
    camera_t *cam = camera_by_conn(event->enc_change.conn_handle);
    if (cam == NULL || cam->discovery_reconnect_pending) {
      return 0;
    }
    struct ble_gap_conn_desc desc;
    int rc = ble_gap_conn_find(event->enc_change.conn_handle, &desc);
    cam->encrypted = event->enc_change.status == 0 && rc == 0 &&
                  desc.sec_state.encrypted;
    if (!cam->encrypted) {
      ESP_LOGW(TAG, "Link not encrypted: status=%d lookup=%d",
               event->enc_change.status, rc);
      schedule_camera_setup_retry(cam);
    }
    if (!cam->encrypted && !cam->rebond_attempted &&
        enc_failure_needs_rebond(event->enc_change.status) &&
        pairing_allowed() && !seen_camera(cam)->pairing_closed) {
      if (rc == 0) {
        // Avoid repeated bond deletion and immediate pairing loops.
        cam->rebond_attempted = true;
        if (delete_camera_bond(&desc)) {
          ESP_LOGW(TAG, "Retrying pairing after missing or invalid camera key");
          start_security(cam);
        } else {
          drop_unencrypted_camera(cam, false);
        }
      } else {
        ESP_LOGW(TAG, "Camera connection lookup failed: %d", rc);
      }
    } else if (!cam->encrypted && has_bonded_peer()) {
      // Keep the bond when pairing is unavailable. A key error alone does
      // not prove that the camera at this address has lost its key.
      drop_unencrypted_camera(
          cam, enc_failure_is_link_loss(event->enc_change.status));
    }
    if (cam->encrypted) {
      seen_camera(cam)->retried_link_loss = false;
      cam->bonded = desc.sec_state.bonded;
      s_link_changed_us = esp_timer_get_time();
      if (ALPHALOC_VERBOSE && cam->bonded) {
        log_bond_kind(&desc.peer_id_addr);
      }
      refresh_bond_count(); // Pairing may have added a bond.
      if (!cam->retried_disc_after_enc && cam->disc_state == DISC_NONE &&
          cam->handles.loc_svc_start == 0 && cam->handles.rem_svc_start == 0) {
        cam->retried_disc_after_enc = true;
        cam->disc_state = DISC_NONE;
        cam->remote_disc_started = false;
        cam->last_disc_attempt_us = esp_timer_get_time();
        start_camera_discovery(cam);
      }
    } else {
      cam->bonded = false;
    }
    publish_camera_status(cam, !cam->encrypted);
    ESP_LOGI(TAG, "Encryption %s", cam->encrypted ? "enabled" : "failed");
    if (cam->encrypted && cam->dd21_pending && cam->handles.chr_dd21 != 0 &&
        !cam->dd21_ready) {
      cam->dd21_pending = false;
      start_dd21_read(cam);
    }
    if (cam->encrypted && cam->notify_pending && cam->handles.cccd_ff02 != 0) {
      enable_notifications(cam);
    }
    return 0;
  }
  case BLE_GAP_EVENT_TERM_FAILURE:
    // The setup timer retries termination without moving its deadline.
    ESP_LOGW(TAG, "Disconnect failed: %d", event->term_failure.status);
    return 0;
  case BLE_GAP_EVENT_CONN_UPDATE_REQ:
  case BLE_GAP_EVENT_L2CAP_UPDATE_REQ: {
    // Accept the camera's choice and leave it in place after setup.
    camera_t *cam = camera_by_conn(event->conn_update_req.conn_handle);
    if (cam != NULL) {
      cam->using_setup_interval = false;
    }
    return 0;
  }
  case BLE_GAP_EVENT_CONN_UPDATE: {
    if (camera_by_conn(event->conn_update.conn_handle) == NULL) {
      return 0;
    }
    if (event->conn_update.status != 0) {
      ESP_LOGW(TAG, "Connection update failed: %d", event->conn_update.status);
      return 0;
    }
#if ALPHALOC_VERBOSE
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) == 0) {
      VLOGI("Connection interval updated to %u x 1.25 ms", desc.conn_itvl);
    }
#endif
    return 0;
  }
  default:
    return 0;
  }
}

static const ble_scan_mode_t *current_scan_mode(void) {
  if (linked_cameras() > 0) {
    bool setup = false;
    for (size_t i = 0; i < CAMERAS_MAX; ++i) {
      const camera_t *cam = &s_cameras[i];
      setup = setup || (camera_linked(cam) && !cam->location_enabled &&
                        !cam->location_state.refused);
    }
    // Leave the radio to a camera that is being set up.
    if (setup || esp_timer_get_time() - s_link_changed_us > FAST_SEARCH_US) {
      return &k_background_scan_mode;
    }
  }
  app_config_t cfg;
  const ble_scan_mode_t *mode =
      config_get_snapshot(s_cfg, &cfg) ? ble_scan_mode(cfg.scan_pct) : NULL;
  return mode ? mode : ble_scan_mode(BLE_SCAN_DEFAULT_PCT);
}

static void start_scan_round(void) {
  const ble_scan_mode_t *mode = current_scan_mode();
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
  if (!scan_wanted()) {
    return;
  }
  s_search_started_us = esp_timer_get_time();
  if (ble_gap_disc_active()) {
    return; // The next round uses the rate that applies then.
  }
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
  unsigned max = max_cameras();
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    camera_t *cam = &s_cameras[i];
    if (!camera_linked(cam)) {
      continue;
    }
    if (ble_gap_conn_find(cam->handles.conn_handle, NULL) ==
        BLE_HS_ENOTCONN) {
      ESP_LOGW(TAG, "Camera link gone without a disconnect");
      camera_link_closed(cam);
      return;
    }
    if (cam->discovery_reconnect_pending) {
      if (now > cam->disconnect_deadline_us) {
        restart_stuck("Disconnecting");
        return;
      }
    } else if (i >= max) {
      ESP_LOGI(TAG, "Fewer cameras allowed now; disconnecting one");
      reconnect_camera_discovery(cam);
    }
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
  if (s_connecting != NULL) {
    if (++s_connect_idle_checks < CONNECT_IDLE_CHECKS_MAX) {
      return;
    }
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find_by_addr(&s_connecting->addr, &desc) == 0) {
      close_untracked_link(&desc);
    }
  }
  s_connect_idle_checks = 0;
  s_connecting = NULL;
  if (!scan_wanted()) {
    return;
  }
  bool searching_only = linked_cameras() == 0;
  if (searching_only) {
    ESP_LOGW(TAG, "No scan or camera connection active; restarting scan");
  }
  ble_start_scan();
  // A restart would also end the link to a camera that works.
  if (searching_only && !ble_gap_disc_active() &&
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
  s_connecting = NULL;
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    clear_link_state(&s_cameras[i]);
    s_cameras[i].require_tz_dst = false;
    s_cameras[i].disconnect_deadline_us = 0;
  }
  s_tz_off_min = cfg ? cfg->tz_offset_min : 0;
  s_dst_off_min = cfg ? cfg->dst_offset_min : 0;
  s_connect_idle_checks = 0;
  s_connect_active_since_us = 0;
  s_link_changed_us = 0;
  s_scan_failed_checks = 0;
  s_scan_round_started_us = 0;
  s_restart_wanted = false;
  s_unsynced_since_us = 0;
  memset(s_seen_devices, 0, sizeof(s_seen_devices));
  atomic_store(&s_forget_pending, false);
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
  bool setup_retry_initialized = true;
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    camera_t *cam = &s_cameras[i];
    if (!cam->setup_retry_initialized) {
      int rc = ble_npl_callout_init(&cam->setup_retry_callout,
                                   nimble_port_get_dflt_eventq(),
                                   camera_setup_retry_cb, cam);
      if (rc == 0) {
        cam->setup_retry_initialized = true;
      } else {
        ESP_LOGE(TAG, "Camera setup retry initialization failed: %d", rc);
        setup_retry_initialized = false;
      }
    }
    if (!cam->dsc_retry_initialized) {
      int rc = ble_npl_callout_init(&cam->dsc_retry_callout,
                                   nimble_port_get_dflt_eventq(), dsc_retry_cb,
                                   cam);
      if (rc == 0) {
        cam->dsc_retry_initialized = true;
      } else {
        ESP_LOGW(TAG, "Descriptor retry initialization failed: %d", rc);
      }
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
  s_client.wakeup_pending = false;
  portEXIT_CRITICAL(&s_client_lock);
  for (size_t i = 0; i < CAMERAS_MAX; ++i) {
    publish_camera_status(&s_cameras[i], true);
  }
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

  nimble_port_freertos_init(ble_host_task);
  // Keep the host running even with a missing timer if retries are exhausted.
  return s_location_callout_initialized && setup_retry_initialized &&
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
