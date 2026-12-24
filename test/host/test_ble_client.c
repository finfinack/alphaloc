// Runs on the development machine, from the project root:
//   test/host/run.sh
//
// Drives src/ble_client.c through a fake NimBLE host. The test sets the time,
// fires the timers and delivers the events that a camera or the Bluetooth
// controller would cause. The fake does not answer GATT requests, so a camera
// link never gets past the start of discovery here.

#include <stdio.h>
#include <string.h>

#include "ble_client.h"
#include "config.h"
#include "fake_nimble.h"

static int s_failures;

static void check(const char *name, bool ok) {
  if (!ok) {
    printf("FAIL %s\n", name);
    s_failures++;
  }
}

// ---- Time and task watchdog ----

#define SECOND 1000000LL
#define WATCHDOG_TIMEOUT_US (5 * SECOND) // CONFIG_ESP_TASK_WDT_TIMEOUT_S.
static int64_t s_now = SECOND;
static bool s_watched;
static int64_t s_last_feed_us;
// When the task watchdog restarted AlphaLoc, 0 if it did not.
static int64_t s_restart_at_us;

int64_t esp_timer_get_time(void) { return s_now; }

const char *esp_err_to_name(esp_err_t err) {
  (void)err;
  return "error";
}

esp_err_t esp_task_wdt_add_user(const char *name,
                                esp_task_wdt_user_handle_t *handle) {
  (void)name;
  *handle = NULL;
  s_watched = true;
  s_last_feed_us = s_now;
  return ESP_OK;
}

esp_err_t esp_task_wdt_reset_user(esp_task_wdt_user_handle_t handle) {
  (void)handle;
  s_last_feed_us = s_now;
  return ESP_OK;
}

// ---- Settings ----

static app_config_t s_cfg;

void config_set_defaults(app_config_t *cfg) {
  memset(cfg, 0, sizeof(*cfg));
  cfg->gps_interval_ms = 5000;
  cfg->max_gps_age_s = 300;
}

void config_validate(app_config_t *cfg) { (void)cfg; }

bool config_get_snapshot(const app_config_t *cfg, app_config_t *out) {
  *out = *cfg;
  return true;
}

// ---- Fake host ----

#define CONN 1 // The handle of the only link.
static const ble_addr_t CAMERA = {0, {1, 2, 3, 4, 5, 6}};
static const ble_addr_t STRANGER = {0, {9, 9, 9, 9, 9, 9}};
// Company ID, device type, protocol version and model code of a Sony camera,
// then the tag that says its pairing menu is closed.
static const uint8_t SONY_ADV[] = {0x2D, 0x01, 0x03, 0x00, 0x64, 0x00,
                                   0x45, 0x31, 0x22, 0xAF, 0x00};

static struct {
  bool synced;
  bool scanning;
  bool scan_stuck; // The scan round does not end.
  int64_t scan_end_us;
  int scan_rc;     // What ble_gap_disc() returns.
  bool connecting; // ble_gap_conn_active().
  bool linked;     // The host has a link to the peer.
  bool terminating;
  bool reset_pending;
  ble_addr_t peer;
  ble_addr_t bonded[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int bonded_count;
  ble_gatt_mtu_fn *mtu_cb;
  void *mtu_arg;
  int svc_rc; // What ble_gattc_disc_svc_by_uuid() returns.
  // Calls made by ble_client.c.
  int scans;
  int connects;
  int terminates;
  int security_starts;
  int svc_discoveries;
  int host_resets;
} s_host;

struct ble_hs_cfg ble_hs_cfg;

static void deliver(struct ble_gap_event *event) {
  ble_client_gap_event_cb(event, NULL);
}

static void fill_conn_desc(struct ble_gap_conn_desc *desc) {
  memset(desc, 0, sizeof(*desc));
  desc->conn_handle = CONN;
  desc->role = BLE_GAP_ROLE_MASTER;
  desc->peer_ota_addr = s_host.peer;
  desc->peer_id_addr = s_host.peer;
  for (int i = 0; i < s_host.bonded_count; ++i) {
    if (memcmp(&s_host.bonded[i], &s_host.peer, sizeof(s_host.peer)) == 0) {
      desc->sec_state.bonded = 1;
    }
  }
}

int ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms,
                 const struct ble_gap_disc_params *params, ble_gap_event_fn *cb,
                 void *cb_arg) {
  (void)own_addr_type;
  (void)params;
  (void)cb;
  (void)cb_arg;
  s_host.scans++;
  if (s_host.scan_rc != 0) {
    return s_host.scan_rc;
  }
  if (!s_host.synced) {
    return BLE_HS_ENOTSYNCED;
  }
  if (s_host.connecting) {
    return BLE_HS_EBUSY;
  }
  if (s_host.scanning) {
    return BLE_HS_EALREADY;
  }
  s_host.scanning = true;
  s_host.scan_end_us = s_now + duration_ms * 1000LL;
  return 0;
}

int ble_gap_disc_cancel(void) {
  s_host.scanning = false;
  return 0;
}

int ble_gap_disc_active(void) { return s_host.scanning; }

int ble_gap_connect(uint8_t own_addr_type, const ble_addr_t *peer_addr,
                    int32_t duration_ms,
                    const struct ble_gap_conn_params *params,
                    ble_gap_event_fn *cb, void *cb_arg) {
  (void)own_addr_type;
  (void)duration_ms;
  (void)params;
  (void)cb;
  (void)cb_arg;
  s_host.connects++;
  s_host.peer = *peer_addr;
  s_host.connecting = true;
  return 0;
}

int ble_gap_conn_active(void) { return s_host.connecting; }

// As NimBLE: a link that was told to end is not told again.
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason) {
  (void)hci_reason;
  s_host.terminates++;
  if (!s_host.linked || conn_handle != CONN) {
    return BLE_HS_ENOTCONN;
  }
  if (s_host.terminating) {
    return BLE_HS_EALREADY;
  }
  s_host.terminating = true;
  return 0;
}

int ble_gap_conn_find(uint16_t handle, struct ble_gap_conn_desc *out_desc) {
  if (!s_host.linked || handle != CONN) {
    return BLE_HS_ENOTCONN;
  }
  if (out_desc != NULL) {
    fill_conn_desc(out_desc);
  }
  return 0;
}

int ble_gap_conn_find_by_addr(const ble_addr_t *addr,
                              struct ble_gap_conn_desc *out_desc) {
  if (!s_host.linked || memcmp(addr, &s_host.peer, sizeof(*addr)) != 0) {
    return BLE_HS_ENOTCONN;
  }
  if (out_desc != NULL) {
    fill_conn_desc(out_desc);
  }
  return 0;
}

int ble_gap_security_initiate(uint16_t conn_handle) {
  (void)conn_handle;
  s_host.security_starts++;
  return 0;
}

int ble_gap_pair_initiate(uint16_t conn_handle) {
  (void)conn_handle;
  return 0;
}

int ble_hs_synced(void) { return s_host.synced; }

// As NimBLE: the reset runs later, from the event loop.
void ble_hs_sched_reset(int reason) {
  (void)reason;
  s_host.host_resets++;
  s_host.reset_pending = true;
}

int ble_hs_id_infer_auto(int privacy, uint8_t *out_addr_type) {
  (void)privacy;
  *out_addr_type = 0;
  return 0;
}

int ble_store_util_bonded_peers(ble_addr_t *out_peer_id_addrs,
                                int *out_num_peers, int max_peers) {
  if (s_host.bonded_count > max_peers) {
    return BLE_HS_ENOMEM;
  }
  memcpy(out_peer_id_addrs, s_host.bonded,
         sizeof(ble_addr_t) * (size_t)s_host.bonded_count);
  *out_num_peers = s_host.bonded_count;
  return 0;
}

int ble_store_util_delete_peer(const ble_addr_t *addr) {
  for (int i = 0; i < s_host.bonded_count; ++i) {
    if (memcmp(&s_host.bonded[i], addr, sizeof(*addr)) == 0) {
      s_host.bonded[i] = s_host.bonded[--s_host.bonded_count];
      return 0;
    }
  }
  return BLE_HS_ENOENT;
}

// The test passes the parsed fields as the advertisement data.
int ble_hs_adv_parse_fields(struct ble_hs_adv_fields *fields,
                            const uint8_t *src, uint8_t src_len) {
  if (src_len != sizeof(*fields)) {
    return BLE_HS_EINVAL;
  }
  memcpy(fields, src, sizeof(*fields));
  return 0;
}

// The GATT client: requests are accepted and never answered. A test can answer
// the MTU request through s_host.mtu_cb.
int ble_gattc_exchange_mtu(uint16_t conn_handle, ble_gatt_mtu_fn *cb,
                           void *cb_arg) {
  (void)conn_handle;
  s_host.mtu_cb = cb;
  s_host.mtu_arg = cb_arg;
  return 0;
}

int ble_gattc_disc_all_svcs(uint16_t conn_handle, ble_gatt_disc_svc_fn *cb,
                            void *cb_arg) {
  (void)conn_handle;
  (void)cb;
  (void)cb_arg;
  return 0;
}

int ble_gattc_disc_svc_by_uuid(uint16_t conn_handle, const ble_uuid_t *uuid,
                               ble_gatt_disc_svc_fn *cb, void *cb_arg) {
  (void)conn_handle;
  (void)uuid;
  (void)cb;
  (void)cb_arg;
  s_host.svc_discoveries++;
  return s_host.svc_rc;
}

int ble_gattc_disc_all_chrs(uint16_t conn_handle, uint16_t start_handle,
                            uint16_t end_handle, ble_gatt_chr_fn *cb,
                            void *cb_arg) {
  (void)conn_handle;
  (void)start_handle;
  (void)end_handle;
  (void)cb;
  (void)cb_arg;
  return 0;
}

int ble_gattc_disc_all_dscs(uint16_t conn_handle, uint16_t start_handle,
                            uint16_t end_handle, ble_gatt_dsc_fn *cb,
                            void *cb_arg) {
  (void)conn_handle;
  (void)start_handle;
  (void)end_handle;
  (void)cb;
  (void)cb_arg;
  return 0;
}

int ble_gattc_read(uint16_t conn_handle, uint16_t attr_handle,
                   ble_gatt_attr_fn *cb, void *cb_arg) {
  (void)conn_handle;
  (void)attr_handle;
  (void)cb;
  (void)cb_arg;
  return 0;
}

int ble_gattc_write_flat(uint16_t conn_handle, uint16_t attr_handle,
                         const void *data, uint16_t data_len,
                         ble_gatt_attr_fn *cb, void *cb_arg) {
  (void)conn_handle;
  (void)attr_handle;
  (void)data;
  (void)data_len;
  (void)cb;
  (void)cb_arg;
  return 0;
}

int ble_gattc_write_long(uint16_t conn_handle, uint16_t attr_handle,
                         uint16_t offset, struct os_mbuf *om,
                         ble_gatt_attr_fn *cb, void *cb_arg) {
  (void)conn_handle;
  (void)attr_handle;
  (void)offset;
  (void)om;
  (void)cb;
  (void)cb_arg;
  return 0;
}

uint16_t ble_att_mtu(uint16_t conn_handle) {
  (void)conn_handle;
  return 256;
}

int ble_uuid_cmp(const ble_uuid_t *a, const ble_uuid_t *b) {
  if (a->type != b->type) {
    return 1;
  }
  if (a->type == BLE_UUID_TYPE_16) {
    return ((const ble_uuid16_t *)a)->value != ((const ble_uuid16_t *)b)->value;
  }
  return memcmp(((const ble_uuid128_t *)a)->value,
                ((const ble_uuid128_t *)b)->value, 16);
}

static struct os_mbuf s_mbuf;

struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len) {
  if (len > sizeof(s_mbuf.buf)) {
    return NULL;
  }
  memcpy(s_mbuf.buf, buf, len);
  s_mbuf.om_data = s_mbuf.buf;
  s_mbuf.om_len = len;
  return &s_mbuf;
}

int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len,
                        uint16_t *out_len) {
  uint16_t len = om->om_len < max_len ? om->om_len : max_len;
  memcpy(flat, om->om_data, len);
  if (out_len != NULL) {
    *out_len = len;
  }
  return om->om_len > max_len ? BLE_HS_EMSGSIZE : 0;
}

void ble_store_config_init(void) {}
void ble_svc_gap_init(void) {}
void ble_svc_gatt_init(void) {}

int ble_svc_gap_device_name_set(const char *name) {
  (void)name;
  return 0;
}

void ble_config_server_register(app_config_t *cfg) { (void)cfg; }
void ble_config_server_on_sync(void) {}

// ---- Callouts and the host task ----

#define CALLOUTS_MAX 16
static struct ble_npl_callout *s_callouts[CALLOUTS_MAX];
static size_t s_callout_count;

int ble_npl_callout_init(struct ble_npl_callout *callout,
                         struct ble_npl_eventq *queue, ble_npl_event_fn *fn,
                         void *arg) {
  (void)queue;
  (void)arg;
  callout->fn = fn;
  callout->armed = false;
  for (size_t i = 0; i < s_callout_count; ++i) {
    if (s_callouts[i] == callout) {
      return 0;
    }
  }
  if (s_callout_count == CALLOUTS_MAX) {
    return BLE_HS_ENOMEM;
  }
  s_callouts[s_callout_count++] = callout;
  return 0;
}

int ble_npl_callout_reset(struct ble_npl_callout *callout,
                          ble_npl_time_t ticks) {
  callout->armed = true;
  callout->due_us = s_now + (int64_t)ticks * 1000;
  return 0;
}

void ble_npl_callout_stop(struct ble_npl_callout *callout) {
  callout->armed = false;
}

esp_err_t nimble_port_init(void) { return ESP_OK; }
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void) { return NULL; }
void nimble_port_run(void) {} // run_until() is the event loop.
void nimble_port_freertos_deinit(void) {}

// Runs the start of the host task, which starts the watchdog callout.
void nimble_port_freertos_init(void (*host_task)(void *param)) {
  host_task(NULL);
}

// ---- What the camera and the controller do ----

static void link_lost(void) {
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISCONNECT};
  fill_conn_desc(&event.disconnect.conn);
  event.disconnect.reason = BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO);
  // As NimBLE: the link is gone before the application hears of it.
  s_host.linked = false;
  s_host.terminating = false;
  deliver(&event);
}

// A host reset ends the scan and all links. Then the host syncs again.
static void host_reset(void) {
  s_host.reset_pending = false;
  bool was_scanning = s_host.scanning;
  s_host.scanning = false;
  s_host.connecting = false;
  if (s_host.linked) {
    link_lost();
  }
  if (was_scanning) {
    struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISC_COMPLETE};
    deliver(&event);
  }
  if (s_host.synced) {
    ble_hs_cfg.sync_cb();
  }
}

// True once the task watchdog has restarted AlphaLoc on the way to time t.
static bool watchdog_restarts_before(int64_t t) {
  if (s_restart_at_us == 0 && s_watched &&
      t - s_last_feed_us > WATCHDOG_TIMEOUT_US) {
    s_restart_at_us = s_last_feed_us + WATCHDOG_TIMEOUT_US;
    s_now = s_restart_at_us;
  }
  return s_restart_at_us != 0;
}

// Lets the time pass until t and runs what becomes due on the way, in order:
// a host reset, the end of a scan round, the callouts. Stops when the task
// watchdog restarts AlphaLoc.
static void run_until(int64_t t) {
  for (;;) {
    if (s_host.reset_pending) {
      host_reset();
      continue;
    }
    struct ble_npl_callout *next = NULL;
    for (size_t i = 0; i < s_callout_count; ++i) {
      struct ble_npl_callout *callout = s_callouts[i];
      if (callout->armed && callout->due_us <= t &&
          (next == NULL || callout->due_us < next->due_us)) {
        next = callout;
      }
    }
    bool round_ends = s_host.scanning && !s_host.scan_stuck &&
                      s_host.scan_end_us <= t &&
                      (next == NULL || s_host.scan_end_us <= next->due_us);
    if (!round_ends && next == NULL) {
      break;
    }
    int64_t due = round_ends ? s_host.scan_end_us : next->due_us;
    if (watchdog_restarts_before(due)) {
      return;
    }
    if (due > s_now) {
      s_now = due;
    }
    if (round_ends) {
      s_host.scanning = false;
      struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISC_COMPLETE};
      deliver(&event);
    } else {
      next->armed = false;
      next->fn(NULL);
    }
  }
  if (!watchdog_restarts_before(t)) {
    s_now = t;
  }
}

static void run_for(int64_t duration_us) { run_until(s_now + duration_us); }

// Starts AlphaLoc anew, with the camera paired and the pairing window closed.
static void boot(bool synced) {
  memset(&s_host, 0, sizeof(s_host));
  s_host.synced = synced;
  s_host.bonded[0] = CAMERA;
  s_host.bonded_count = 1;
  for (size_t i = 0; i < s_callout_count; ++i) {
    s_callouts[i]->armed = false;
  }
  s_now += 100 * SECOND;
  s_watched = false;
  s_restart_at_us = 0;
  config_set_defaults(&s_cfg);
  ble_client_init(&s_cfg);
  ble_client_set_pairing_window(false);
  if (synced) {
    ble_hs_cfg.sync_cb();
  }
}

// Returns true if the advertisement made the client start a connection.
static bool advert(const ble_addr_t *addr, const uint8_t *mfg_data,
                   uint8_t len) {
  struct ble_hs_adv_fields fields = {.mfg_data = mfg_data,
                                     .mfg_data_len = len};
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISC};
  event.disc.addr = *addr;
  event.disc.data = (const uint8_t *)&fields;
  event.disc.length_data = sizeof(fields);
  int before = s_host.connects;
  deliver(&event);
  return s_host.connects != before;
}

static bool camera_advert(void) {
  return advert(&CAMERA, SONY_ADV, sizeof(SONY_ADV));
}

// The connection attempt succeeded.
static void connected(void) {
  s_host.connecting = false;
  s_host.linked = true;
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_CONNECT};
  event.connect.conn_handle = CONN;
  deliver(&event);
}

// The connection attempt ended without a link.
static void connect_failed(int status) {
  s_host.connecting = false;
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_CONNECT};
  event.connect.status = status;
  event.connect.conn_handle = BLE_HS_CONN_HANDLE_NONE;
  deliver(&event);
}

static void encryption_result(int status) {
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_ENC_CHANGE};
  event.enc_change.conn_handle = CONN;
  event.enc_change.status = status;
  deliver(&event);
}

// The camera answers the MTU request, so setup goes on to the discovery of its
// services. The fake never answers that, so setup does not complete.
static void mtu_answered(void) {
  struct ble_gatt_error ok = {.status = 0};
  if (!s_host.mtu_cb) {
    check("MTU exchange started", false);
    return;
  }
  s_host.mtu_cb(CONN, &ok, 185, s_host.mtu_arg);
}

// ---- Tests ----

static void test_adverts(void) {
  boot(true);
  check("scan starts when the host has synced",
        s_host.scans == 1 && s_host.scanning);
  // The device type with its bytes swapped.
  const uint8_t swapped[] = {0x2D, 0x01, 0x00, 0x03, 0x64, 0x00,
                             0x45, 0x31, 0x22, 0xAF, 0x00};
  check("no camera", !advert(&CAMERA, swapped, sizeof(swapped)));
  check("unpaired camera, window closed",
        !advert(&STRANGER, SONY_ADV, sizeof(SONY_ADV)));
  check("paired camera", camera_advert());
  check("scan stops for the connection", !s_host.scanning);
}

static void test_scan_rounds(void) {
  boot(true);
  run_for(10 * SECOND);
  // Rounds of 3 s: at 0, 3, 6 and 9 s.
  check("a new round follows each round",
        s_host.scans == 4 && s_host.scanning);
  check("watchdog fed while scanning", s_restart_at_us == 0);
}

static void test_link(void) {
  boot(true);
  camera_advert();
  connected();
  check("connected", ble_client_is_connected());
  check("security started", s_host.security_starts == 1);
  encryption_result(0);
  check("bonded", ble_client_is_bonded());
  int scans = s_host.scans;
  link_lost();
  check("disconnected", !ble_client_is_connected() && !ble_client_is_bonded() &&
                            !ble_client_is_accepting_location());
  check("scan after disconnect", s_host.scans == scans + 1 && s_host.scanning);
}

static void test_connect_failed(void) {
  boot(true);
  camera_advert();
  int scans = s_host.scans;
  connect_failed(BLE_HS_ETIMEOUT);
  check("scan after failed connect",
        s_host.scans == scans + 1 && !ble_client_is_connected());
}

// NimBLE can drop a connection attempt without an event.
static void test_connect_dropped(void) {
  boot(true);
  camera_advert();
  s_host.connecting = false;
  int scans = s_host.scans;
  run_for(50 * SECOND);
  check("waits for the attempt", s_host.scans == scans);
  run_for(11 * SECOND);
  check("scans again after 60 s", s_host.scans == scans + 1);
  check("nothing to close", s_host.terminates == 0);
}

static void test_setup_deadline(void) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  mtu_answered();
  run_for(59 * SECOND);
  check("setup may take 59 s", s_host.terminates == 0);
  run_for(6 * SECOND);
  check("incomplete setup ends the link", s_host.terminates >= 1);
  link_lost();
  check("scan after setup timeout",
        !ble_client_is_connected() && s_host.scanning);
}

// With the pairing window closed the pairing is kept and the camera waits.
static void test_key_failure(void) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING));
  check("link dropped", s_host.terminates == 1);
  int64_t failed_us = s_now;
  link_lost();
  check("pairing kept", s_host.bonded_count == 1);
  run_until(failed_us + 14 * SECOND);
  check("ignored for 15 s", !camera_advert());
  run_until(failed_us + 15 * SECOND);
  check("tried again after 15 s", camera_advert());
}

int main(void) {
  test_adverts();
  test_scan_rounds();
  test_link();
  test_connect_failed();
  test_connect_dropped();
  test_setup_deadline();
  test_key_failure();
  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
