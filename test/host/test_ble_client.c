// Runs on the development machine, from the project root:
//   test/host/run.sh
//
// Drives src/ble_client.c through a fake NimBLE host. The test sets the time,
// fires the timers and delivers the events that a camera or the Bluetooth
// controller would cause. The location tests also simulate GATT responses.

#include <assert.h>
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
  cfg->max_cameras = 1;
}

void config_validate(app_config_t *cfg) { (void)cfg; }

bool config_get_snapshot(const app_config_t *cfg, app_config_t *out) {
  *out = *cfg;
  return true;
}

// ---- Status of the first camera ----

static bool ble_client_is_connected(void) {
  return ble_client_camera_status(0) != BLE_CAMERA_OFF;
}
static bool ble_client_is_bonded(void) {
  return ble_client_camera_status(0) >= BLE_CAMERA_WAIT;
}
static bool ble_client_is_accepting_location(void) {
  return ble_client_camera_status(0) >= BLE_CAMERA_IDLE;
}
static bool ble_client_location_delivered(void) {
  return ble_client_camera_status(0) == BLE_CAMERA_OK;
}

// ---- Fake host ----

static const ble_addr_t CAMERA = {0, {1, 2, 3, 4, 5, 6}};
static const ble_addr_t STRANGER = {0, {9, 9, 9, 9, 9, 9}};
// Company ID, device type, protocol version and model code of a Sony camera,
// then the tag that says its pairing menu is closed.
static const uint8_t SONY_ADV[] = {0x2D, 0x01, 0x03, 0x00, 0x64, 0x00,
                                   0x45, 0x31, 0x22, 0xAF, 0x00};
// As SONY_ADV, but the tag says that the pairing menu is open.
static const uint8_t SONY_ADV_OPEN[] = {0x2D, 0x01, 0x03, 0x00, 0x64, 0x00,
                                        0x45, 0x31, 0x22, 0xEF, 0x00};

// The send tests opt into a camera by setting its MTU. Other tests drive the
// MTU callback by hand and leave discovery unanswered.
enum {
  LOC = 10, DD01 = 12, DD11 = 15, DD21 = 17, DD30 = 19, DD31 = 21,
  REMOTE = 30, FF02 = 32,
};

typedef struct {
  enum { SERVICE, CHARS, DESCRIPTORS, READ, WRITE } kind;
  uint16_t handle;
  union {
    ble_gatt_disc_svc_fn *service;
    ble_gatt_chr_fn *chr;
    ble_gatt_dsc_fn *dsc;
    ble_gatt_attr_fn *attr;
  };
  void *arg;
  unsigned rounds;
} request_t;

typedef struct {
  uint16_t mtu;
  bool silent;
  bool no_lock; // Older cameras have neither DD30 nor DD31.
  bool no_remote;
  int fail_remote, fail_dd01, fail_ff02, reject_ff02;
  int remote_starts, dd01_starts, dd01_writes, ff02_writes, ff02_reads;
  int all_services, all_chars;
  int start_rc;
  bool fail_mbuf;
  int write_status; // Camera response to DD11.
  int writes, long_writes, outstanding, peak, full, disconnects;
  uint8_t last_second;
  request_t queue[4]; // CONFIG_BT_NIMBLE_GATT_MAX_PROCS
  size_t count;
  struct ble_npl_callout reply;
} fake_camera_t;

// A link and the camera at its other end. The test and the events it delivers
// refer to the selected one.
typedef struct {
  bool linked; // The host has a link to the peer.
  bool terminating;
  bool encrypted;
  bool securing; // An encryption or pairing procedure is running.
  ble_addr_t peer;
  ble_gatt_mtu_fn *mtu_cb;
  void *mtu_arg;
  fake_camera_t camera;
} link_t;
static link_t s_links[2];
static link_t *s_link = s_links;
#define CONN ((uint16_t)(s_link - s_links + 1)) // The connection handle.
#define s_camera (s_link->camera)

static void restore_link(link_t **previous) { s_link = *previous; }

static link_t *select_link(uint16_t conn_handle) {
  link_t *previous = s_link;
  if (conn_handle == 1 || conn_handle == 2) {
    s_link = &s_links[conn_handle - 1];
  }
  return previous;
}

// Selects a link until the end of the block.
#define ON_LINK(conn_handle)                                                   \
  link_t *previous_link __attribute__((cleanup(restore_link))) =               \
      select_link(conn_handle);                                                \
  (void)previous_link

static struct {
  bool fail_init;
  bool fail_callouts;
  bool synced;
  bool scanning;
  bool scan_stuck; // The scan round does not end.
  int64_t scan_end_us;
  int scan_rc;     // What ble_gap_disc() returns.
  bool connecting; // ble_gap_conn_active().
  int connect_rc;
  bool peripheral;
  bool reset_pending;
  ble_addr_t bonded[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int bonded_count;
  // The records with the key of each peer. NimBLE keeps them apart from its
  // list of our own key records, which is bonded[] above.
  struct ble_store_value_sec peer_keys[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  int peer_key_count;
  int bonded_rc;   // What ble_store_util_bonded_peers() returns.
  int peer_key_rc;
  int delete_rc;
  int security_rc; // What ble_gap_security_initiate() returns, if not 0.
  int svc_rc; // What ble_gattc_disc_svc_by_uuid() returns.
  // Calls made by ble_client.c.
  int scans;
  unsigned scan_pct; // Of the last scan round.
  int connects;
  int32_t connect_timeout_ms;
  bool default_params;
  struct ble_gap_conn_params params;
  int interval_updates;
  struct ble_gap_upd_params update;
  int terminates;
  int security_starts;
  int pairings; // Security starts without a key of the peer: NimBLE pairs.
  int callout_resets;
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
  desc->role = s_host.peripheral ? BLE_GAP_ROLE_SLAVE : BLE_GAP_ROLE_MASTER;
  desc->peer_ota_addr = s_link->peer;
  desc->peer_id_addr = s_link->peer;
  desc->peer_id_addr.type &= 1;
  desc->sec_state.encrypted = s_link->encrypted;
  for (int i = 0; i < s_host.bonded_count; ++i) {
    if (ble_addr_cmp(&s_host.bonded[i], &desc->peer_id_addr) == 0) {
      desc->sec_state.bonded = 1;
    }
  }
}

int ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms,
                 const struct ble_gap_disc_params *params, ble_gap_event_fn *cb,
                 void *cb_arg) {
  (void)own_addr_type;
  (void)cb;
  (void)cb_arg;
  s_host.scans++;
  s_host.scan_pct = 100U * params->window / params->itvl;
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
  s_host.connect_timeout_ms = duration_ms;
  s_host.default_params = params == NULL;
  if (params) {
    s_host.params = *params;
  }
  (void)cb;
  (void)cb_arg;
  s_host.connects++;
  check("scan stopped before connecting", !s_host.scanning);
  if (s_link->linked) {
    s_link = &s_links[s_links[0].linked];
    assert(!s_link->linked);
  }
  s_link->peer = *peer_addr;
  s_host.connecting = s_host.connect_rc == 0;
  return s_host.connect_rc;
}

int ble_gap_conn_active(void) { return s_host.connecting; }

int ble_gap_update_params(uint16_t conn_handle,
                          const struct ble_gap_upd_params *params) {
  ON_LINK(conn_handle);
  check("update on camera link", s_link->linked);
  s_host.interval_updates++;
  s_host.update = *params;
  return 0;
}

// As NimBLE: a link that was told to end is not told again.
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason) {
  (void)hci_reason;
  ON_LINK(conn_handle);
  s_host.terminates++;
  if (!s_link->linked) {
    return BLE_HS_ENOTCONN;
  }
  if (s_link->terminating) {
    return BLE_HS_EALREADY;
  }
  s_link->terminating = true;
  return 0;
}

int ble_gap_conn_find(uint16_t handle, struct ble_gap_conn_desc *out_desc) {
  ON_LINK(handle);
  if (!s_link->linked) {
    return BLE_HS_ENOTCONN;
  }
  if (out_desc != NULL) {
    fill_conn_desc(out_desc);
  }
  return 0;
}

int ble_gap_conn_find_by_addr(const ble_addr_t *addr,
                              struct ble_gap_conn_desc *out_desc) {
  for (uint16_t handle = 1; handle <= 2; ++handle) {
    ON_LINK(handle);
    if (s_link->linked && memcmp(addr, &s_link->peer, sizeof(*addr)) == 0) {
      return ble_gap_conn_find(handle, out_desc);
    }
  }
  return BLE_HS_ENOTCONN;
}

// As NimBLE: encrypts with the key of the peer and pairs without one. Pairing
// is refused when no bond slot is free. Only one link at a time can do either.
int ble_gap_security_initiate(uint16_t conn_handle) {
  ON_LINK(conn_handle);
  s_host.security_starts++;
  if (s_links[0].securing + s_links[1].securing > s_link->securing) {
    return BLE_HS_ENOMEM;
  }
  if (s_host.security_rc != 0) {
    return s_host.security_rc;
  }
  struct ble_store_key_sec key = {.peer_addr = s_link->peer};
  key.peer_addr.type &= 1;
  struct ble_store_value_sec value;
  if (ble_store_read_peer_sec(&key, &value) == 0 && value.ltk_present) {
    s_link->securing = true;
    return 0;
  }
  if (s_host.bonded_count >= MYNEWT_VAL(BLE_STORE_MAX_BONDS) ||
      s_host.peer_key_count >= MYNEWT_VAL(BLE_STORE_MAX_BONDS)) {
    return BLE_HS_ENOTSUP;
  }
  s_host.pairings++;
  s_link->securing = true;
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
  if (s_host.bonded_rc != 0) {
    return s_host.bonded_rc;
  }
  memcpy(out_peer_id_addrs, s_host.bonded,
         sizeof(ble_addr_t) * (size_t)s_host.bonded_count);
  *out_num_peers = s_host.bonded_count;
  return 0;
}

// As NimBLE's bond store: the all-zero address as a key matches every record.
static bool store_addr_matches(const ble_addr_t *stored,
                               const ble_addr_t *key) {
  return ble_addr_cmp(key, BLE_ADDR_ANY) == 0 || ble_addr_cmp(stored, key) == 0;
}

int ble_store_read_peer_sec(const struct ble_store_key_sec *key_sec,
                            struct ble_store_value_sec *value_sec) {
  if (s_host.peer_key_rc) {
    return s_host.peer_key_rc;
  }
  for (int i = 0; i < s_host.peer_key_count; ++i) {
    if (store_addr_matches(&s_host.peer_keys[i].peer_addr,
                           &key_sec->peer_addr)) {
      *value_sec = s_host.peer_keys[i];
      return 0;
    }
  }
  return BLE_HS_ENOENT;
}

// As NimBLE: deletes every record of the peer. None is not an error.
int ble_store_util_delete_peer(const ble_addr_t *addr) {
  if (s_host.delete_rc) {
    return s_host.delete_rc;
  }
  for (int i = s_host.bonded_count - 1; i >= 0; --i) {
    if (store_addr_matches(&s_host.bonded[i], addr)) {
      s_host.bonded[i] = s_host.bonded[--s_host.bonded_count];
    }
  }
  for (int i = s_host.peer_key_count - 1; i >= 0; --i) {
    if (store_addr_matches(&s_host.peer_keys[i].peer_addr, addr)) {
      s_host.peer_keys[i] = s_host.peer_keys[--s_host.peer_key_count];
    }
  }
  return 0;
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

static void link_lost(void);

// One ATT request at a time, with a 60 ms round trip. Count whole procedures
// separately so that overlap is visible even though replies are serialized.
static void schedule_reply(void) {
  if (s_camera.count > 0 && !s_camera.reply.armed) {
    unsigned ms = s_camera.silent ? 30000 : 60 * s_camera.queue[0].rounds;
    ble_npl_callout_reset(&s_camera.reply, ms);
  }
}

static int enqueue(request_t request) {
  if (!s_camera.mtu) {
    return 0;
  }
  if (s_camera.count == sizeof(s_camera.queue) / sizeof(s_camera.queue[0])) {
    s_camera.full++;
    return BLE_HS_ENOMEM;
  }
  if (!request.rounds) {
    request.rounds = 1;
  }
  s_camera.queue[s_camera.count++] = request;
  schedule_reply();
  return 0;
}

static void characteristic(request_t req, uint16_t handle, uint16_t uuid) {
  struct ble_gatt_error ok = {0};
  struct ble_gatt_chr chr = {
      .def_handle = handle - 1, .val_handle = handle,
      .uuid.u16 = {.u.type = BLE_UUID_TYPE_16, .value = uuid}};
  req.chr(CONN, &ok, &chr, req.arg);
}

static void finish_request(int status) {
  assert(s_camera.count > 0);
  request_t req = s_camera.queue[0];
  memmove(s_camera.queue, s_camera.queue + 1,
          --s_camera.count * sizeof(request_t));
  struct ble_gatt_error ok = {0};
  struct ble_gatt_error end = {.status = status ? status : BLE_HS_EDONE};
  switch (req.kind) {
  case SERVICE:
    if (!status && req.handle && !(req.handle == REMOTE && s_camera.no_remote)) {
      struct ble_gatt_svc svc = {.start_handle = req.handle,
                                 .end_handle = req.handle + 12};
      req.service(CONN, &ok, &svc, req.arg);
    }
    req.service(CONN, &end, NULL, req.arg);
    break;
  case CHARS:
    if (!status && req.handle == LOC) {
      characteristic(req, DD01, 0xDD01);
      characteristic(req, DD11, 0xDD11);
      characteristic(req, DD21, 0xDD21);
      if (!s_camera.no_lock) {
        characteristic(req, DD30, 0xDD30);
        characteristic(req, DD31, 0xDD31);
      }
    } else if (!status && req.handle == REMOTE) {
      characteristic(req, FF02, 0xFF02);
    }
    req.chr(CONN, &end, NULL, req.arg);
    break;
  case DESCRIPTORS:
    if (!status) {
      struct ble_gatt_dsc dsc = {
          .handle = req.handle + 1,
          .uuid.u16 = {.u.type = BLE_UUID_TYPE_16,
                       .value = BLE_GATT_DSC_CLT_CFG_UUID16}};
      req.dsc(CONN, &ok, req.handle, &dsc, req.arg);
    }
    req.dsc(CONN, &end, req.handle, NULL, req.arg);
    break;
  case READ:
  case WRITE: {
    uint8_t flags[] = {1, 0, 0, 0, 2};
    struct os_mbuf om = {.om_data = flags, .om_len = sizeof(flags)};
    struct ble_gatt_attr attr = {.handle = req.handle, .om = &om};
    if (req.handle == DD11) {
      s_camera.outstanding--;
      if (status == 0) {
        status = s_camera.write_status;
      }
    } else if (!status && req.kind == WRITE && req.handle == FF02 + 1 &&
               s_camera.ff02_writes <= s_camera.reject_ff02) {
      status = BLE_HS_ATT_ERR(0x80);
    }
    struct ble_gatt_error result = {.status = status};
    req.attr(CONN, &result, &attr, req.arg);
    break;
  }
  }
}

static void camera_reply(struct ble_npl_event *event) {
  ON_LINK((uint16_t)((link_t *)event->arg - s_links + 1));
  if (s_camera.silent) {
    finish_request(BLE_HS_ETIMEOUT);
    link_lost();
    return;
  }
  finish_request(0);
  schedule_reply();
}

int ble_gattc_exchange_mtu(uint16_t conn_handle, ble_gatt_mtu_fn *cb,
                           void *cb_arg) {
  ON_LINK(conn_handle);
  s_link->mtu_cb = cb;
  s_link->mtu_arg = cb_arg;
  return 0;
}

int ble_gattc_disc_all_svcs(uint16_t conn_handle, ble_gatt_disc_svc_fn *cb,
                            void *cb_arg) {
  ON_LINK(conn_handle);
  s_camera.all_services++;
  return enqueue((request_t){.kind = SERVICE, .service = cb, .arg = cb_arg});
}

int ble_gattc_disc_svc_by_uuid(uint16_t conn_handle, const ble_uuid_t *uuid,
                               ble_gatt_disc_svc_fn *cb, void *cb_arg) {
  ON_LINK(conn_handle);
  s_host.svc_discoveries++;
  if (s_host.svc_rc) {
    return s_host.svc_rc;
  }
  assert(uuid->type == BLE_UUID_TYPE_128);
  const ble_uuid128_t *sony = (const ble_uuid128_t *)uuid;
  uint16_t handle = sony->value[13] == 0xDD ? LOC : REMOTE;
  if (handle == REMOTE && ++s_camera.remote_starts <= s_camera.fail_remote) {
    return BLE_HS_ENOMEM;
  }
  return enqueue((request_t){.kind = SERVICE, .handle = handle,
                             .service = cb, .arg = cb_arg});
}

int ble_gattc_disc_all_chrs(uint16_t conn_handle, uint16_t start_handle,
                            uint16_t end_handle, ble_gatt_chr_fn *cb,
                            void *cb_arg) {
  ON_LINK(conn_handle);
  assert(end_handle > start_handle);
  if (start_handle == 1 && end_handle == 0xFFFF) {
    s_camera.all_chars++;
  }
  return enqueue((request_t){.kind = CHARS, .handle = start_handle,
                             .chr = cb, .arg = cb_arg});
}

int ble_gattc_disc_all_dscs(uint16_t conn_handle, uint16_t start_handle,
                            uint16_t end_handle, ble_gatt_dsc_fn *cb,
                            void *cb_arg) {
  ON_LINK(conn_handle);
  assert(end_handle > start_handle);
  if (start_handle == DD01 && ++s_camera.dd01_starts <= s_camera.fail_dd01) {
    return BLE_HS_ENOMEM;
  }
  return enqueue((request_t){.kind = DESCRIPTORS, .handle = start_handle,
                             .dsc = cb, .arg = cb_arg});
}

int ble_gattc_read(uint16_t conn_handle, uint16_t attr_handle,
                   ble_gatt_attr_fn *cb, void *cb_arg) {
  ON_LINK(conn_handle);
  if (attr_handle == FF02 + 1) {
    s_camera.ff02_reads++;
  }
  return enqueue((request_t){.kind = READ, .handle = attr_handle,
                             .attr = cb, .arg = cb_arg});
}

static int camera_write(uint16_t handle, const uint8_t *data, uint16_t len,
                        ble_gatt_attr_fn *cb, void *arg, bool long_write) {
  if (handle == DD11 && s_camera.start_rc) {
    return s_camera.start_rc;
  }
  if (handle == DD01 + 1) {
    s_camera.dd01_writes++;
  } else if (handle == FF02 + 1) {
    if (++s_camera.ff02_writes <= s_camera.fail_ff02) {
      return BLE_HS_ENOMEM;
    }
  }
  // Prepare writes carry MTU - 5 bytes, followed by one Execute Write.
  unsigned part = s_camera.mtu - 5;
  unsigned rounds = long_write ? (len + part - 1) / part + 1 : 1;
  int rc = enqueue((request_t){.kind = WRITE, .handle = handle, .attr = cb,
                               .arg = arg, .rounds = rounds});
  if (rc == 0 && handle == DD11) {
    assert(len > 25);
    s_camera.last_second = data[25];
    s_camera.writes++;
    s_camera.long_writes += long_write;
    if (++s_camera.outstanding > s_camera.peak) {
      s_camera.peak = s_camera.outstanding;
    }
  }
  return rc;
}

int ble_gattc_write_flat(uint16_t conn_handle, uint16_t attr_handle,
                         const void *data, uint16_t data_len,
                         ble_gatt_attr_fn *cb, void *cb_arg) {
  ON_LINK(conn_handle);
  return camera_write(attr_handle, data, data_len, cb, cb_arg, false);
}

int ble_gattc_write_long(uint16_t conn_handle, uint16_t attr_handle,
                         uint16_t offset, struct os_mbuf *om,
                         ble_gatt_attr_fn *cb, void *cb_arg) {
  ON_LINK(conn_handle);
  assert(offset == 0);
  return camera_write(attr_handle, om->om_data, om->om_len, cb, cb_arg, true);
}

uint16_t ble_att_mtu(uint16_t conn_handle) {
  ON_LINK(conn_handle);
  return s_camera.mtu ? s_camera.mtu : 256;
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
  if (s_camera.fail_mbuf || len > sizeof(s_mbuf.buf)) {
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

// ---- Callouts and the host task ----

#define CALLOUTS_MAX 16
static struct ble_npl_callout *s_callouts[CALLOUTS_MAX];
static size_t s_callout_count;

int ble_npl_callout_init(struct ble_npl_callout *callout,
                         struct ble_npl_eventq *queue, ble_npl_event_fn *fn,
                         void *arg) {
  (void)queue;
  if (s_host.fail_callouts) {
    return BLE_HS_ENOMEM;
  }
  callout->fn = fn;
  callout->arg = arg;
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
  s_host.callout_resets++;
  if (s_host.fail_callouts) {
    return BLE_HS_ENOMEM;
  }
  callout->armed = true;
  callout->due_us = s_now + (int64_t)ticks * 1000;
  return 0;
}

void ble_npl_callout_stop(struct ble_npl_callout *callout) {
  callout->armed = false;
}

esp_err_t nimble_port_init(void) { return s_host.fail_init ? ESP_FAIL : ESP_OK; }
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void) { return NULL; }
void nimble_port_run(void) {} // run_until() is the event loop.
void nimble_port_freertos_deinit(void) {}

// Runs the start of the host task, which starts the watchdog callout.
void nimble_port_freertos_init(void (*host_task)(void *param)) {
  host_task(NULL);
}

// ---- What the camera and the controller do ----

static void link_lost(void) {
  s_camera.disconnects++;
  while (s_camera.count) {
    finish_request(BLE_HS_ENOTCONN);
  }
  ble_npl_callout_stop(&s_camera.reply);
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISCONNECT};
  fill_conn_desc(&event.disconnect.conn);
  event.disconnect.reason = BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO);
  // As NimBLE: the link is gone before the application hears of it.
  s_link->linked = false;
  s_link->encrypted = false;
  s_link->terminating = false;
  s_link->securing = false;
  deliver(&event);
}

// A host reset ends the scan and all links. Then the host syncs again.
static void host_reset(void) {
  s_host.reset_pending = false;
  bool was_scanning = s_host.scanning;
  s_host.scanning = false;
  s_host.connecting = false;
  for (uint16_t handle = 1; handle <= 2; ++handle) {
    ON_LINK(handle);
    if (s_link->linked) {
      link_lost();
    }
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
      struct ble_npl_event event = {.arg = next->arg};
      next->fn(&event);
    }
  }
  if (!watchdog_restarts_before(t)) {
    s_now = t;
  }
}

static void run_for(int64_t duration_us) { run_until(s_now + duration_us); }

// Stores a complete pairing: our own key record and the key of the peer.
static void add_bond(const ble_addr_t *addr) {
  assert(s_host.bonded_count < MYNEWT_VAL(BLE_STORE_MAX_BONDS));
  assert(s_host.peer_key_count < MYNEWT_VAL(BLE_STORE_MAX_BONDS));
  s_host.bonded[s_host.bonded_count++] = *addr;
  s_host.peer_keys[s_host.peer_key_count++] = (struct ble_store_value_sec){
      .peer_addr = *addr, .ltk_present = 1, .sc = 1};
}

// Starts AlphaLoc anew, with the camera paired and the pairing window closed.
static void boot(bool synced) {
  memset(&s_host, 0, sizeof(s_host));
  memset(s_links, 0, sizeof(s_links));
  s_link = s_links;
  ble_client_set_focus_callback(NULL, NULL);
  s_host.synced = synced;
  add_bond(&CAMERA);
  for (size_t i = 0; i < s_callout_count; ++i) {
    s_callouts[i]->armed = false;
  }
  s_now += 100 * SECOND;
  s_watched = false;
  s_restart_at_us = 0;
  config_set_defaults(&s_cfg);
  check("BLE started", ble_client_init(&s_cfg));
  ble_client_set_pairing_window(false);
  if (synced) {
    ble_hs_cfg.sync_cb();
  }
}

// Returns true if the advertisement made the client start a connection.
static bool advert_report(const ble_addr_t *addr, uint8_t type,
                          struct ble_hs_adv_fields fields) {
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISC};
  event.disc.event_type = type;
  event.disc.addr = *addr;
  event.disc.data = (const uint8_t *)&fields;
  event.disc.length_data = sizeof(fields);
  int before = s_host.connects;
  deliver(&event);
  return s_host.connects != before;
}

static bool advert(const ble_addr_t *addr, const uint8_t *mfg_data,
                   uint8_t len) {
  struct ble_hs_adv_fields fields = {.mfg_data = mfg_data,
                                     .mfg_data_len = len};
  return advert_report(addr, BLE_HCI_ADV_RPT_EVTYPE_ADV_IND, fields);
}

static bool camera_advert(void) {
  return advert(&CAMERA, SONY_ADV, sizeof(SONY_ADV));
}

// The connection attempt succeeded.
static void connected(void) {
  s_host.connecting = false;
  s_link->linked = true;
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
  s_link->encrypted = status == 0; // As NimBLE: set before the event.
  s_link->securing = false;
  deliver(&event);
}

// The camera answers the MTU request, so setup goes on to the discovery of its
// services. Only the location tests answer discovery requests.
static void mtu_answered(void) {
  struct ble_gatt_error ok = {.status = 0};
  if (!s_link->mtu_cb) {
    check("MTU exchange started", false);
    return;
  }
  s_link->mtu_cb(CONN, &ok, ble_att_mtu(CONN), s_link->mtu_arg);
}

// ---- Tests ----

// Exercise startup failures before the first boot initializes the callouts.
static void test_init_failures(void) {
  config_set_defaults(&s_cfg);
  s_host.fail_init = true;
  check("NimBLE failure reported", !ble_client_init(&s_cfg));
  s_host.fail_init = false;
  s_host.fail_callouts = true;
  check("missing timers reported", !ble_client_init(&s_cfg));
  s_host.fail_callouts = false;
}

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
  struct ble_hs_adv_fields sony = {.mfg_data = SONY_ADV,
                                   .mfg_data_len = sizeof(SONY_ADV)};
  check("skip scannable-only camera",
        !advert_report(&CAMERA, BLE_HCI_ADV_RPT_EVTYPE_SCAN_IND, sony));
  check("skip nonconnectable camera",
        !advert_report(&CAMERA, BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND, sony));
  check("still scanning", s_host.scanning);
  check("paired camera", camera_advert());
  check("ten second connect timeout", s_host.connect_timeout_ms == 10000);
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

// NimBLE can reuse the connection handle before a late MTU reply arrives.
static void test_answer_from_old_link(void) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  ble_gatt_mtu_fn *old_cb = s_link->mtu_cb;
  void *old_arg = s_link->mtu_arg;
  assert(old_cb);
  link_lost();

  s_link->mtu_cb = NULL;
  check("reconnect on the same handle", camera_advert());
  connected();
  encryption_result(0);
  struct ble_gatt_error ok = {.status = 0};
  old_cb(CONN, &ok, 185, old_arg);
  check("old MTU reply ignored", s_host.svc_discoveries == 0);
  mtu_answered();
  check("current MTU reply starts discovery", s_host.svc_discoveries == 1);
}

static void test_deadline_spans_rediscovery(void) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  s_host.svc_rc = BLE_HS_ENOMEM; // Each discovery fails to start.
  mtu_answered();
  run_for(59 * SECOND);
  check("retry discovery on the encrypted link",
        s_host.svc_discoveries >= 10 && s_host.security_starts == 1 &&
            ble_client_is_bonded() && !s_host.terminates);
  run_for(6 * SECOND);
  check("rediscovery does not extend setup", s_host.terminates >= 1);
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
  check("camera menu open outside window",
        advert(&CAMERA, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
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

// ---- Pairing ----

static const ble_addr_t CAMERA_B = {0, {2, 2, 2, 2, 2, 2}};
static const ble_addr_t CAMERA_C = {0, {3, 3, 3, 3, 3, 3}};

static void test_key_failure_in_window(int status) {
  boot(true);
  ble_client_set_pairing_window(true);
  check("paired camera with menu closed connects", camera_advert());
  connected();
  encryption_result(status);
  check("closed menu preserves both records",
        s_host.bonded_count == 1 && s_host.peer_key_count == 1);
  check("closed menu ends link without pairing",
        s_host.terminates == 1 && !s_host.pairings);
  link_lost();
  run_for(14 * SECOND);
  check("failed camera waits", !camera_advert());
  run_for(SECOND);
  check("retry with menu open",
        advert(&CAMERA, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  connected();
  encryption_result(status);
  check("open menu allows replacement",
        !s_host.bonded_count && !s_host.peer_key_count &&
            s_host.pairings == 1 && s_host.terminates == 1);

  boot(true);
  add_bond(&CAMERA_B);
  add_bond(&CAMERA_C);
  ble_client_set_pairing_window(true);
  // Older cameras can omit the pairing tag after the eight-byte header.
  check("paired camera without tag connects", advert(&CAMERA, SONY_ADV, 8));
  connected();
  encryption_result(status);
  check("untagged camera can replace its own bond in a full store",
        s_host.bonded_count == 2 && s_host.peer_key_count == 2 &&
            s_host.pairings == 1 && !s_host.terminates);
}

// An unpaired Sony camera with its pairing menu open.
static bool stranger_advert(void) {
  return advert(&STRANGER, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN));
}

// The number of paired cameras that the web page shows.
static int shown_bonds(void) {
  int count;
  int max;
  ble_client_get_bond_count(&count, &max);
  return count;
}

// A further camera pairs only while the pairing window is open.
static void test_pairing_window(void) {
  boot(true);
  add_bond(&CAMERA_B);
  run_for(11 * SECOND); // The first 10 s belong to paired cameras.
  check("unpaired camera, window closed", !stranger_advert());
  check("two cameras counted", shown_bonds() == 2);
  ble_client_set_pairing_window(true);
  check("unpaired camera, window open", stranger_advert());
  connected();
  check("pairing started", s_host.pairings == 1);
}

static void test_name_in_scan_response(void) {
  boot(true);
  ble_client_set_pairing_window(true);
  strcpy(s_cfg.camera_name_prefix, "ILCE");
  run_for(11 * SECOND);
  check("wait for camera name", !stranger_advert());
  const uint8_t name[] = "ILCE-7";
  struct ble_hs_adv_fields fields = {.name = name, .name_len = sizeof(name) - 1};
  check("name in scan response completes match",
        advert_report(&STRANGER, BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP, fields));
}

static void test_bond_store_full(void) {
  boot(true);
  add_bond(&CAMERA_B);
  add_bond(&CAMERA_C);
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  check("full store skips new camera", !stranger_advert());
  check("full store accepts paired camera", camera_advert());
  connected();
  check("paired camera uses stored key",
        s_host.security_starts == 1 && !s_host.pairings && !s_host.terminates);
  link_lost();
  check("forget full store", ble_client_forget_cameras());
  run_for(11 * SECOND);
  check("new camera after forget", stranger_advert());
  connected();
  check("pairing after forget", s_host.pairings == 1);

  boot(true);
  add_bond(&CAMERA_B);
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  check("new camera with one free slot", stranger_advert());
  // NimBLE can refuse pairing even if the local record count shows space.
  s_host.security_rc = BLE_HS_ENOTSUP;
  connected();
  check("pairing refused ends link immediately", s_host.terminates == 1);
  link_lost();
  s_host.security_rc = 0;
  run_for(11 * SECOND);
  check("refused camera ignored", !stranger_advert());
  run_for(4 * SECOND);
  check("refused camera retried after 15 seconds", stranger_advert());
}

// Paired means that NimBLE has the key of the camera, not only our own record.
static void test_bond_without_key(void) {
  boot(true);
  s_host.peer_key_count = 0; // The key of the camera was never saved.
  check("no key, window closed: not connected", !camera_advert());
  check("no key: still counted", shown_bonds() == 1);
  run_for(11 * SECOND);
  check("no key: pairing stays locked", !stranger_advert());

  boot(true);
  s_host.peer_keys[0].ltk_present = 0;
  check("empty key, window closed: not connected", !camera_advert());

  boot(true);
  s_host.peer_key_count = 0;
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  check("no key, window open: connected",
        advert(&CAMERA, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  connected();
  check("no key, window open: leftover deleted, then paired",
        s_host.bonded_count == 0 && s_host.pairings == 1);
  add_bond(&CAMERA);
  encryption_result(0);
  check("repaired pairing counted", shown_bonds() == 1);
  link_lost();
  ble_client_set_pairing_window(false);
  check("repaired pairing reconnects outside window", camera_advert());
  connected();
  check("stored key reused", s_host.security_starts == 2 && s_host.pairings == 1);
}

static void test_first_pairing(void) {
  boot(true);
  s_host.bonded_count = 0;
  s_host.peer_key_count = 0;
  check("nothing paired: connected with the window closed", stranger_advert());
  connected();
  check("nothing paired: pairs", s_host.pairings == 1);
  // The user confirms on the camera, which takes longer than the retry.
  run_for(4500000);
  check("pairing survives the security retry",
        s_host.security_starts == 2 && s_host.terminates == 0);
}

static void test_bond_list_unreadable(void) {
  boot(true);
  s_host.bonded_rc = BLE_HS_ENOMEM;
  run_for(11 * SECOND);
  check("list unreadable: pairing stays locked", !stranger_advert());
  check("list unreadable: no camera counts as paired", !camera_advert());
  check("last good count retained", shown_bonds() == 1);
}

static void test_partial_bond_recovery(void) {
  boot(true);
  s_host.bonded_count = 0; // Only the peer key was restored.
  run_for(11 * SECOND);
  check("peer key alone keeps pairing closed", !stranger_advert());
  check("peer key alone needs a window to repair",
        !advert(&CAMERA, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  check("forget queued", ble_client_forget_cameras());
  run_for(SECOND);
  check("forget clears orphan peer key", s_host.peer_key_count == 0);
  check("first pairing possible after forget", stranger_advert());

  boot(true);
  check("camera seen with both keys", camera_advert());
  s_host.peer_key_count = 0;
  connected();
  check("key rechecked at connection",
        s_host.terminates == 1 && s_host.security_starts == 0);

  boot(true);
  ble_client_set_pairing_window(true);
  check("camera seen before read error", camera_advert());
  s_host.peer_key_rc = BLE_HS_ENOMEM;
  connected();
  check("read error preserves bond even in window",
        s_host.bonded_count == 1 && s_host.peer_key_count == 1 &&
            s_host.terminates == 1 && s_host.security_starts == 0);

  boot(true);
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  s_host.peer_key_count = 0;
  s_host.delete_rc = BLE_HS_EBUSY;
  check("incomplete bond selected in window",
        advert(&CAMERA, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  connected();
  check("cleanup failure stops pairing",
        s_host.terminates == 1 && s_host.security_starts == 0);
}

static void test_identity_address(void) {
  boot(true);
  ble_addr_t resolved = CAMERA;
  resolved.type = 2;
  check("resolved identity matches stored camera",
        advert(&resolved, SONY_ADV, sizeof(SONY_ADV)));
  connected();
  check("resolved identity uses stored key",
        s_host.security_starts == 1 && s_host.pairings == 0);
  encryption_result(0);
  check("resolved identity bonded", ble_client_is_bonded());
}

static void test_encryption_reported_but_off(void) {
  boot(true);
  camera_advert();
  connected();
  // Status 0, but the link is not encrypted.
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_ENC_CHANGE};
  event.enc_change.conn_handle = CONN;
  s_link->encrypted = false;
  deliver(&event);
  check("unencrypted link is not taken as paired", !ble_client_is_bonded());
  check("unencrypted link is ended", s_host.terminates == 1);
  check("unencrypted link never starts discovery", s_link->mtu_cb == NULL);
}

// NimBLE's bond store takes the all-zero address as "any peer".
static void test_all_zero_address(void) {
  static const ble_addr_t ZERO = {0, {0, 0, 0, 0, 0, 0}};
  boot(true);
  add_bond(&CAMERA_B);
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  check("all-zero address ignored even in the window",
        !advert(&ZERO, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  check("valid camera accepted",
        advert(&CAMERA, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  connected();
  s_link->peer = ZERO; // The controller reports a wildcard during rebonding.
  encryption_result(BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING));
  check("all-zero address: no pairing deleted",
        s_host.bonded_count == 2 && s_host.peer_key_count == 2);
}

// The link is up, encryption ends with this status, then the link is gone.
static void encryption_fails(int status) {
  connected();
  encryption_result(status);
  link_lost();
}

// A link that breaks while it is being encrypted says nothing about the key.
static void test_link_lost_while_encrypting(void) {
  boot(true);
  camera_advert();
  encryption_fails(BLE_HS_ENOTCONN);
  run_for(SECOND);
  check("first loss: tried again at once", camera_advert());
  int64_t failed_us = s_now;
  encryption_fails(BLE_HS_ENOTCONN);
  run_until(failed_us + SECOND);
  check("second loss in a row: ignored", !camera_advert());
  run_until(failed_us + 15 * SECOND - 1);
  check("second loss in a row: ignored for 15 s", !camera_advert());
  run_until(failed_us + 15 * SECOND);
  check("second loss in a row: tried again after 15 s", camera_advert());
  connected();
  encryption_result(0);
  link_lost();
  camera_advert();
  encryption_fails(BLE_HS_ENOTCONN);
  run_for(SECOND);
  check("loss after a good link: tried again at once", camera_advert());

  boot(true);
  camera_advert();
  encryption_fails(BLE_HS_HCI_ERR(BLE_ERR_CONN_SPVN_TMO));
  run_for(SECOND);
  check("loss reported by the controller: tried again at once",
        camera_advert());

  // 30 s without an answer is not a lost link.
  boot(true);
  camera_advert();
  failed_us = s_now;
  encryption_fails(BLE_HS_ETIMEOUT);
  run_until(failed_us + SECOND);
  check("no answer: ignored", !camera_advert());
  run_until(failed_us + 15 * SECOND);
  check("no answer: tried again after 15 s", camera_advert());
  check("no answer: pairing kept", s_host.bonded_count == 1);
}

static void test_loss_per_camera(void) {
  boot(true);
  add_bond(&CAMERA_B);
  check("first camera connects", camera_advert());
  encryption_fails(BLE_HS_ENOTCONN);
  check("second camera connects",
        advert(&CAMERA_B, SONY_ADV, sizeof(SONY_ADV)));
  encryption_fails(BLE_HS_ENOTCONN);
  check("second camera gets its own retry",
        advert(&CAMERA_B, SONY_ADV, sizeof(SONY_ADV)));

  boot(true);
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  check("unpaired camera connects", stranger_advert());
  encryption_fails(BLE_HS_ENOTCONN);
  run_for(11 * SECOND);
  check("unpaired camera still waits 15 s", !stranger_advert());
  run_for(4 * SECOND);
  check("unpaired camera can try again", stranger_advert());
}

// ---- Location delivery ----

static gps_fix_t s_fix;

static void send_fix(void *ctx) {
  (void)ctx;
  s_fix.last_fix_time_us = s_now;
  if (s_fix.valid) {
    ble_client_send_location(&s_fix);
  }
}

static void connect_camera(void) {
  check("camera selected", camera_advert());
  connected();
  encryption_result(0);
  mtu_answered();
  run_for(2 * SECOND);
  check("first location delivered", ble_client_location_delivered());
}

static void prepare_camera(uint16_t mtu) {
  boot(true);
  s_camera.mtu = mtu;
  check("camera reply timer",
        ble_npl_callout_init(&s_camera.reply, NULL, camera_reply, s_link) == 0);
  s_fix = (gps_fix_t){.valid = true, .time_valid = true,
                      .year = 2026, .month = 12, .day = 24};
  ble_client_set_focus_callback(send_fix, NULL);
}

static void start_camera(uint16_t mtu) {
  prepare_camera(mtu);
  connect_camera();
  check("one initial write", s_camera.writes == 1);
  check("write type matches MTU", s_camera.long_writes == (mtu == 23));
}

static void notify(uint16_t handle, uint8_t *data, uint16_t len,
                   bool indication) {
  struct os_mbuf om = {.om_data = data, .om_len = len};
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_NOTIFY_RX};
  event.notify_rx.conn_handle = CONN;
  event.notify_rx.attr_handle = handle;
  event.notify_rx.om = &om;
  event.notify_rx.indication = indication;
  deliver(&event);
}

static void focus(void) {
  uint8_t data[] = {0x02, 0x3F, 0x20};
  notify(FF02, data, sizeof(data), false);
}

static void linking(bool on) {
  uint8_t data[] = {0x03, 0x01, 0x02, on};
  notify(DD01, data, sizeof(data), false);
}

static void test_mtu_unanswered(void) {
  prepare_camera(23);
  camera_advert();
  connected();
  encryption_result(0);
  check("MTU requested", s_link->mtu_cb != NULL);
  run_for(5 * SECOND);
  check("allow five seconds for MTU reply", !s_host.terminates);
  run_for(SECOND);
  check("unanswered MTU ends link", s_host.terminates == 1);
  mtu_answered();
  check("late MTU reply ignored", !s_host.svc_discoveries);
  link_lost();
  s_link->mtu_cb = NULL;
  check("reconnect after MTU timeout", camera_advert());
  connected();
  encryption_result(0);
  check("skip MTU on retry", !s_link->mtu_cb && s_host.svc_discoveries == 1);
  run_for(10 * SECOND);
  check("deliver with long writes", s_host.terminates == 1 &&
        s_camera.long_writes == 1 && ble_client_location_delivered());

  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  run_for(5 * SECOND);
  mtu_answered();
  run_for(10 * SECOND);
  check("slow MTU reply keeps link",
        !s_host.terminates && s_host.svc_discoveries == 1);
}

static void test_setup_interval(void) {
  prepare_camera(256);
  check("15 ms setup", camera_advert() && !s_host.default_params &&
        s_host.params.itvl_min == 12 && s_host.params.itvl_max == 12 &&
        s_host.params.scan_window == 16 && s_host.params.scan_itvl == 16 &&
        s_host.params.supervision_timeout == 256);
  connect_failed(BLE_HS_ETIMEOUT);
  check("timeout keeps fast setup", camera_advert() && !s_host.default_params);
  connect_failed(BLE_HS_ECONTROLLER);
  connect_camera();
  check("failed setup uses defaults throughout next link",
        s_host.default_params && !s_host.interval_updates);
  link_lost();
  add_bond(&CAMERA_B);
  check("fallback is per camera",
        advert(&CAMERA_B, SONY_ADV, sizeof(SONY_ADV)) && !s_host.default_params);

  boot(true);
  s_host.connect_rc = BLE_HS_EINVAL;
  camera_advert();
  s_host.connect_rc = 0;
  check("controller rejected setup parameters",
        camera_advert() && s_host.default_params);

  boot(true);
  camera_advert();
  s_host.connecting = false;
  link_lost();
  check("loss before connect event uses defaults",
        camera_advert() && s_host.default_params);

  start_camera(256);
  check("restore default range after enable", !s_host.default_params &&
        s_host.interval_updates == 1 && s_host.update.itvl_min == 24 &&
        s_host.update.itvl_max == 40 && s_host.update.supervision_timeout == 256);
  linking(false);
  linking(true);
  run_for(SECOND);
  check("no second update on re-enable", s_host.interval_updates == 1);
  link_lost();
  connect_camera();
  check("new link gets fast setup again",
        !s_host.default_params && s_host.interval_updates == 2);
}

static void test_camera_interval_request(uint8_t type) {
  prepare_camera(256);
  camera_advert();
  connected();
  struct ble_gap_event event = {.type = type};
  event.conn_update_req.conn_handle = CONN;
  check("accept camera interval", ble_client_gap_event_cb(&event, NULL) == 0);
  encryption_result(0);
  mtu_answered();
  run_for(2 * SECOND);
  check("keep camera interval",
        ble_client_location_delivered() && !s_host.interval_updates);
}

static void test_interval_during_enable(bool disconnect) {
  prepare_camera(256);
  s_fix.valid = false;
  camera_advert();
  connected();
  encryption_result(0);
  mtu_answered();
  // Stop at the first unlock write, before the camera replies.
  int64_t deadline = s_now + 2 * SECOND;
  while (s_camera.reply.armed && s_camera.queue[0].handle != DD30 &&
         s_camera.reply.due_us <= deadline) {
    run_until(s_camera.reply.due_us);
  }
  assert(s_camera.count && s_camera.queue[0].handle == DD30);
  check("short interval through unlock", !s_host.interval_updates);
  if (disconnect) {
    link_lost(); // Completes DD30 with BLE_HS_ENOTCONN before DISCONNECT.
    check("no interval update on link loss", !s_host.interval_updates);
    check("lost during unlock uses defaults",
          camera_advert() && s_host.default_params);
    return;
  }
  finish_request(BLE_HS_ATT_ERR(0x9D));
  check("linking off restores interval without GPS", s_host.interval_updates == 1);
  link_lost();
  camera_advert();
  connected();
  encryption_result(0);
  mtu_answered();
  run_for(2 * SECOND);
  check("no fix needed to restore interval", s_host.interval_updates == 2);
}

static void test_leap_second(void) {
  prepare_camera(256);
  s_fix.day = 31;
  s_fix.hour = 23;
  s_fix.minute = 59;
  s_fix.second = 60;
  connect_camera();
  check("leap second sent as zero",
        s_camera.writes == 1 && s_camera.last_second == 0);
}

static void test_location_queue(uint16_t mtu) {
  start_camera(mtu);
  send_fix(NULL);
  run_for(10000);
  s_fix.second = 1;
  focus();
  run_for(10000);
  check("focus waits for the periodic write", s_camera.writes == 2);
  s_fix.second = 2;
  focus();
  run_for(SECOND);
  check("only the latest waiting position is sent",
        s_camera.writes == 3 && s_camera.last_second == 2);
  for (int i = 0; i < 6; i++) {
    focus();
    run_for(20000);
  }
  run_for(SECOND);
  check("burst serialized", s_camera.peak == 1 && !s_camera.outstanding);
  check("no procedure exhaustion", !s_camera.full);

  int before = s_camera.writes;
  s_camera.start_rc = BLE_HS_ENOMEM;
  send_fix(NULL);
  run_for(10000);
  s_camera.start_rc = 0;
  send_fix(NULL);
  run_for(SECOND);
  check("failed start releases sender", s_camera.writes == before + 1);

  send_fix(NULL);
  run_for(10000);
  s_fix.last_fix_time_us = s_now - s_cfg.max_gps_age_s * SECOND + 20000;
  check("nearly expired fix queued", ble_client_send_location(&s_fix));
  run_for(SECOND);
  check("age checked again after waiting", s_camera.writes == before + 2);
}

static void test_camera_stall(uint16_t mtu) {
  start_camera(mtu);
  s_camera.silent = true;
  for (int i = 0; i < 7; i++) {
    send_fix(NULL);
    run_for(5 * SECOND);
  }
  check("stalled camera holds one write",
        s_camera.peak == 1 && s_camera.writes == 2 && !s_camera.full);
  check("stack timeout ends link once",
        s_camera.disconnects == 1 && s_host.terminates == 0);
  s_camera.silent = false;
  connect_camera();
}

static void test_service_change(uint16_t handle, bool indication) {
  prepare_camera(256);
  uint8_t changed[] = {1, 0, 0xFF, 0xFF};
  uint8_t partial[] = {0x10, 0, 0x20, 0};
  uint8_t longer[] = {1, 0, 0xFF, 0xFF, 0};
  for (int i = 0; i < 10; ++i) {
    if (!s_link->linked) {
      check("camera reconnects after service change", camera_advert());
      connected();
      encryption_result(0);
    }
    notify(handle, partial, sizeof(partial), indication);
    check("partial service change keeps link", !s_link->terminating);
    notify(handle, longer, sizeof(longer), indication);
    check("matching prefix alone keeps link", !s_link->terminating);
    notify(handle, changed, sizeof(changed), indication);
    if (s_link->terminating) {
      // A duplicate before disconnect must not use up the next retry.
      notify(handle, changed, sizeof(changed), indication);
      link_lost();
    }
  }
  check("keep third link despite repeated service changes",
        s_host.connects == 3 && s_host.terminates == 2 && s_link->linked);
  if (!s_link->linked) {
    return;
  }
  mtu_answered();
  run_for(2 * SECOND);
  check("location after repeated service changes",
        ble_client_location_delivered());
  notify(DD01, changed, sizeof(changed), indication);
  notify(FF02, changed, sizeof(changed), indication);
  check("Sony messages never trigger rediscovery", !s_link->terminating);
  notify(handle, changed, sizeof(changed), indication);
  check("accepted location resets service change count", s_link->terminating);
}

static void test_service_change_per_camera(void) {
  boot(true);
  add_bond(&CAMERA_B);
  uint8_t changed[] = {1, 0, 0xFF, 0xFF};
  const ble_addr_t *peers[] = {&CAMERA, &CAMERA, &CAMERA_B, &CAMERA};
  for (size_t i = 0; i < sizeof(peers) / sizeof(peers[0]); ++i) {
    check("select camera", advert(peers[i], SONY_ADV, sizeof(SONY_ADV)));
    connected();
    encryption_result(0);
    notify(3, changed, sizeof(changed), true);
    check("each camera has its own reconnect limit",
          s_link->terminating == (i < 3));
    link_lost();
  }
}

static void test_interrupted_write(void) {
  start_camera(23);
  send_fix(NULL);
  run_for(10000);
  focus();
  run_for(10000);
  link_lost();
  connect_camera();

  send_fix(NULL);
  run_for(10000);
  uint8_t changed[] = {1, 0, 0xFF, 0xFF};
  notify(3, changed, sizeof(changed), false);
  check("service change ends link", s_link->terminating);
  link_lost();
  connect_camera();

  int before = s_camera.writes;
  send_fix(NULL);
  run_for(10000);
  linking(false);
  linking(true);
  run_for(2 * SECOND);
  check("linking resumes after interrupted write",
        s_camera.writes == before + 2 && ble_client_location_delivered());
  check("long writes never overlap", s_camera.peak == 1);
}

static void test_link_off_during_enable(uint16_t handle) {
  start_camera(256);
  linking(false);
  run_for(11 * SECOND); // First retry after the 10 s refusal interval.
  if (handle == DD31) {
    run_for(60000); // DD30 answered, DD31 still pending.
  }
  check("retry waiting for enable reply",
        s_camera.count == 1 && s_camera.queue[0].handle == handle);
  int before = s_camera.writes;
  linking(false);
  s_camera.write_status = BLE_HS_ATT_ERR(0x9D);
  run_for(2 * SECOND);
  check("late enable ignored", !ble_client_is_accepting_location());
  check("no write after linking off", s_camera.writes == before);
  s_camera.write_status = 0;
  linking(true);
  run_for(2 * SECOND);
  check("linking on restores delivery",
        s_camera.writes == before + 1 && ble_client_location_delivered());
}

static void test_new_enable_before_old_reply(void) {
  start_camera(256);
  linking(false);
  linking(true);
  linking(false);
  linking(true);
  check("new enable issued immediately", s_camera.count == 2);
  run_for(120000);
  check("old reply cannot finish new enable", !ble_client_is_accepting_location());
  run_for(SECOND);
  check("only new enable triggers a write",
        s_camera.writes == 2 && ble_client_location_delivered());
}

// Three generic rejections suspend location until the next enable attempt.
static void reject_three_locations(void) {
  s_camera.write_status = BLE_HS_ATT_ERR(0x80);
  for (int i = 0; i < 3; i++) {
    send_fix(NULL);
    run_for(i == 2 ? 61000 : 5 * SECOND);
  }
  check("third rejection suspends delivery", !ble_client_is_accepting_location());
}

static void publish_for(unsigned seconds) {
  for (unsigned i = 0; i < seconds; i += 5) {
    run_for(5 * SECOND);
    send_fix(NULL);
  }
}

static void test_location_start_failures(uint16_t mtu, bool fail_mbuf) {
  start_camera(mtu);
  s_camera.fail_mbuf = fail_mbuf;
  s_camera.start_rc = fail_mbuf ? 0 : BLE_HS_ENOMEM;
  publish_for(10);
  run_for(SECOND);
  check("two failed starts tolerated", !s_host.terminates &&
        s_camera.writes == 1 && ble_client_is_accepting_location());
  send_fix(NULL);
  run_for(SECOND);
  check("third failed start reconnects", s_host.terminates == 1 &&
        !ble_client_is_accepting_location());
  link_lost();
  s_camera.fail_mbuf = false;
  s_camera.start_rc = 0;
  connect_camera();
  check("delivery resumes after reconnect", s_camera.writes == 2);
}

static void test_transient_start_failures(void) {
  start_camera(256);
  for (int i = 0; i < 2; i++) {
    s_camera.start_rc = BLE_HS_ENOMEM;
    publish_for(10);
    run_for(SECOND);
    s_camera.start_rc = 0;
    send_fix(NULL);
    run_for(SECOND);
    check("good start clears failures", !s_host.terminates &&
          s_camera.writes == i + 2 && ble_client_location_delivered());
  }
  s_camera.start_rc = BLE_HS_ENOTCONN;
  publish_for(60);
  run_for(SECOND);
  check("lost link waits for disconnect",
        !s_host.terminates && s_camera.writes == 3);
}

static void test_optional_subscriptions(void) {
  start_camera(256);
  publish_for(60);
  check("subscribe once", s_camera.remote_starts == 1 &&
        s_camera.dd01_starts == 1 && s_camera.dd01_writes == 1 &&
        s_camera.ff02_writes == 1);
#if ALPHALOC_VERBOSE
  check("verbose subscription readback", s_camera.ff02_reads == 1);
#else
  check("no release subscription readback", s_camera.ff02_reads == 0);
#endif

  prepare_camera(256);
  s_camera.no_remote = true;
  connect_camera();
  publish_for(600);
  check("missing remote stops after service scan",
        s_camera.remote_starts == 1 && s_camera.all_services == 1 &&
        !s_camera.all_chars && !s_camera.ff02_writes && s_camera.writes > 100);

  prepare_camera(256);
  s_camera.fail_remote = s_camera.fail_dd01 = 1;
  connect_camera();
  check("wait for next location", !s_camera.dd01_writes && !s_camera.ff02_writes);
  send_fix(NULL);
  run_for(SECOND);
  check("retry both discovery starts", s_camera.remote_starts == 2 &&
        s_camera.dd01_starts == 2 && s_camera.dd01_writes == 1 &&
        s_camera.ff02_writes == 1);

  prepare_camera(256);
  s_camera.fail_remote = s_camera.fail_dd01 = 200;
  connect_camera();
  publish_for(600);
  check("limit discovery starts", s_camera.remote_starts == 3 &&
        s_camera.dd01_starts == 3 && s_camera.writes > 100 && !s_host.terminates);

  prepare_camera(256);
  s_camera.fail_ff02 = 200;
  connect_camera();
  publish_for(600);
  check("limit failed focus subscription starts", s_camera.ff02_writes == 3 &&
        s_camera.writes > 100 && !s_host.terminates);

  prepare_camera(256);
  s_camera.reject_ff02 = 1;
  connect_camera();
  publish_for(60);
  run_for(SECOND);
  check("retry rejected focus subscription once", s_camera.ff02_writes == 2);
  int before = s_camera.writes;
  focus();
  run_for(SECOND);
  check("focus still sends immediately", s_camera.writes == before + 1);

  prepare_camera(256);
  s_camera.reject_ff02 = 200;
  connect_camera();
  publish_for(600);
  run_for(SECOND);
  check("limit rejected focus subscriptions", s_camera.ff02_writes == 3 &&
        s_camera.writes > 100 && !s_host.terminates);
  link_lost();
  s_camera.reject_ff02 = 0;
  connect_camera();
  check("retry focus on new link", s_camera.ff02_writes == 4);
}

static void test_reenable_without_fix(bool no_lock) {
  prepare_camera(256);
  s_camera.no_lock = no_lock;
  connect_camera();
  reject_three_locations();
  s_camera.write_status = 0;
  s_fix.valid = false;
  int before = s_camera.writes;
  publish_for(500);
  check("idle link stays up", !s_host.terminates && !s_restart_at_us);
  check("no stale position sent", s_camera.writes == before);
  s_fix.valid = true;
  send_fix(NULL);
  run_for(SECOND);
  check("delivery resumes on next fix", ble_client_location_delivered());
}

static void test_persistent_rejections(bool no_lock) {
  prepare_camera(256);
  s_camera.no_lock = no_lock;
  connect_camera();
  reject_three_locations();
  publish_for(60);
  check("no early disconnect", s_host.terminates == 0);
  publish_for(10);
  check("continued rejections still force reconnect", s_host.terminates > 0);
}

static void test_reenable_with_fix(void) {
  start_camera(256);
  reject_three_locations();
  s_camera.write_status = 0;
  publish_for(120);
  check("accepted writes clear the deadline",
        !s_host.terminates && ble_client_location_delivered());

  s_camera.write_status = BLE_HS_ATT_ERR(0x9F);
  publish_for(120);
  check("camera refusal keeps link open",
        !s_host.terminates && !ble_client_is_accepting_location());
}

static void test_controller_silent(void) {
  boot(true);
  run_for(600 * SECOND);
  check("no restart while synced", !s_restart_at_us);

  s_host.synced = false;
  run_for(20 * SECOND);
  s_host.synced = true;
  ble_hs_cfg.sync_cb();
  run_for(600 * SECOND);
  check("temporary sync loss tolerated", !s_restart_at_us);

  s_host.synced = false;
  int64_t lost_at = s_now;
  run_for(29 * SECOND);
  check("no early restart on sync loss", !s_restart_at_us);
  run_for(10 * SECOND);
  check("watchdog restarts after sustained sync loss",
        s_restart_at_us >= lost_at + 35 * SECOND &&
        s_restart_at_us <= lost_at + 36 * SECOND);
}

static void test_controller_dead(void) {
  boot(true);
  s_host.synced = false;
  run_for(40 * SECOND);
  check("first restart", s_restart_at_us != 0);
  for (int i = 0; i < 2; i++) {
    boot(false);
    run_for(29 * SECOND);
    check("wait for sync on each boot", !s_restart_at_us);
    run_for(10 * SECOND);
    check("restart if controller never responds", s_restart_at_us != 0);
  }
  boot(false);
  run_for(3600 * SECOND);
  check("stay up after three unsuccessful restarts", !s_restart_at_us);

  s_host.synced = true;
  ble_hs_cfg.sync_cb();
  run_for(SECOND);
  s_host.synced = false;
  run_for(40 * SECOND);
  check("sync restores restart budget", s_restart_at_us != 0);
}

// The camera does not answer the MTU request, so the client ends the link.
static void force_reconnect(void) {
  struct ble_gatt_error error = {.status = BLE_HS_ETIMEOUT};
  assert(s_link->mtu_cb);
  s_link->mtu_cb(CONN, &error, 0, s_link->mtu_arg);
}

// The controller never reports the end of a connection attempt.
static void test_connect_stuck(void) {
  boot(true);
  camera_advert();
  run_for(195 * SECOND);
  check("allow 180 s from first active check", s_restart_at_us == 0);
  run_for(15 * SECOND);
  check("restart when connecting never ends", s_restart_at_us != 0);
}

// A paired camera that advertises but cannot be connected: every attempt ends
// with an event and the next one starts at once. That is not one stuck
// attempt.
static void test_connect_retries(void) {
  boot(true);
  bool tried = true;
  for (int i = 0; i < 120; ++i) {
    tried = camera_advert() && tried;
    run_for(s_host.connect_timeout_ms * 1000LL);
    connect_failed(BLE_HS_ETIMEOUT);
    run_for(SECOND / 2);
  }
  check("camera tried again after each failure", tried);
  check("20 min of failed connection attempts",
        s_restart_at_us == 0 && s_host.host_resets == 0);
  // The last attempt never ends.
  camera_advert();
  run_for(210 * SECOND);
  check("a stuck attempt after that is still noticed", s_restart_at_us != 0);
}

// The controller never reports the end of a link that was told to end.
static void test_disconnect_stuck(bool term_failure) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  force_reconnect();
  check("link told to end", s_host.terminates == 1);
  if (term_failure) {
    struct ble_gap_event event = {.type = BLE_GAP_EVENT_TERM_FAILURE};
    event.term_failure.conn_handle = CONN;
    event.term_failure.status = BLE_HS_HCI_ERR(0x0C);
    deliver(&event);
  }
  run_for(60 * SECOND);
  check("60 s to end a link is not stuck", s_restart_at_us == 0);
  run_for(20 * SECOND);
  check("restart when the link never ends", s_restart_at_us != 0);
}

static void test_disconnect_late(void) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  force_reconnect();
  run_for(5 * SECOND);
  int scans = s_host.scans;
  link_lost();
  check("scan after a late disconnect",
        s_host.scans == scans + 1 && !ble_client_is_connected());
  run_for(600 * SECOND);
  check("no restart after a late disconnect", s_restart_at_us == 0);
}

// NimBLE dropped the link without telling the client.
static void test_link_vanished(void) {
  boot(true);
  camera_advert();
  connected();
  s_link->linked = false;
  run_for(10 * SECOND);
  check("vanished link noticed by the scan check",
        !ble_client_is_connected() && s_host.scanning);
  check("vanished link needs no terminate", s_host.terminates == 0);

  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  s_link->linked = false;
  force_reconnect();
  check("vanished link noticed when ending it",
        s_host.terminates == 1 && !ble_client_is_connected() &&
            s_host.scanning);
  run_for(600 * SECOND);
  check("no restart for a vanished link",
        s_restart_at_us == 0 && s_host.terminates == 1);
}

static void test_scan_start_fails(void) {
  boot(true);
  s_host.scanning = false;
  s_host.scan_rc = BLE_HS_ECONTROLLER;
  run_for(55 * SECOND);
  check("5 failed scan starts are not stuck", s_restart_at_us == 0);
  run_for(15 * SECOND);
  check("restart when no scan can be started", s_restart_at_us != 0);
}

// NimBLE cannot stop a scan round, which then counts as active forever.
static void test_scan_round_stuck(void) {
  boot(true);
  s_host.scan_stuck = true;
  run_for(35 * SECOND);
  check("30 s scan round is not stuck", s_host.host_resets == 0);
  run_for(10 * SECOND);
  check("host reset for a stuck scan round", s_host.host_resets == 1);
  check("scan after the host reset", s_host.scanning);
  // The reset did not help: one reset per 30 to 40 s, no restart.
  run_for(200 * SECOND);
  check("stuck scan round resets the host again",
        s_host.host_resets >= 5 && s_host.host_resets <= 7);
  check("no restart for a stuck scan round", s_restart_at_us == 0);
  s_host.scan_stuck = false;
  int resets = s_host.host_resets;
  run_for(600 * SECOND);
  check("no host reset once rounds end again", s_host.host_resets == resets);
}

// A link is reported although no connection attempt is waiting for it.
static void test_unexpected_link(void) {
  boot(true);
  s_link->peer = CAMERA;
  connected();
  check("unexpected link closed",
        s_host.terminates == 1 && !ble_client_is_connected());
  link_lost();
  check("still scanning", s_host.scanning);

  boot(true);
  s_host.peripheral = true;
  connected();
  check("leave peripheral link alone", !s_host.terminates);
}

// NimBLE set up a link but never reported it.
static void test_unreported_link(void) {
  boot(true);
  camera_advert();
  s_host.connecting = false;
  s_link->linked = true;
  int scans = s_host.scans;
  run_for(61 * SECOND);
  check("unreported link closed",
        s_host.terminates == 1 && s_host.scans == scans + 1);
}

static void test_forget(void) {
  start_camera(256);
  s_host.fail_callouts = true;
  check("forget scheduling failure reported", !ble_client_forget_cameras());
  s_host.fail_callouts = false;
  int resets = s_host.callout_resets;
  check("forget accepted", ble_client_forget_cameras());
  check("duplicate forget accepted", ble_client_forget_cameras());
  check("forget scheduled once", s_host.callout_resets == resets + 1);
  run_for(SECOND);
  check("forget stops location delivery immediately",
        !ble_client_is_accepting_location() &&
        !ble_client_send_location(&s_fix));
  int count, max;
  ble_client_get_bond_count(&count, &max);
  check("pairings deleted", count == 0 && s_host.bonded_count == 0);
  check("link told to end after forgetting", s_host.terminates == 1);
  // As for every link that was told to end: restart if it never ends.
  run_for(80 * SECOND);
  check("restart when the forgotten link never ends", s_restart_at_us != 0);
}

static void test_forget_again(void) {
  boot(true);
  check("first forget accepted", ble_client_forget_cameras());
  run_for(10000);
  int resets = s_host.callout_resets;
  check("later forget scheduled", ble_client_forget_cameras() &&
        s_host.callout_resets == resets + 1);

  // A new start drops the pending request.
  boot(true);
  check("forget accepted after restart", ble_client_forget_cameras());
  run_for(10000);
  check("forget ran after restart", shown_bonds() == 0);
}

static void test_host_reset_while_connected(void) {
  start_camera(256);
  host_reset();
  check("host reset clears camera", !ble_client_is_connected() &&
        !ble_client_is_accepting_location() && s_host.scanning);
  connect_camera();
  run_for(600 * SECOND);
  check("camera survives after host reset", ble_client_is_connected() &&
        !s_host.terminates && !s_restart_at_us && !s_host.host_resets);
}

static void test_no_false_restart(void) {
  boot(true);
  run_for(12 * 3600 * SECOND);
  check("12 h of scanning", s_restart_at_us == 0 && s_host.host_resets == 0);
  camera_advert();
  connected();
  encryption_result(0);
  mtu_answered();
  run_for(59 * SECOND);
  check("59 s of setup", s_restart_at_us == 0 && s_host.terminates == 0);
  run_for(30 * SECOND);
  check("setup deadline ends the link", s_host.terminates >= 1);
  run_for(2 * SECOND);
  link_lost();
  run_for(3600 * SECOND);
  check("1 h after a setup timeout",
        s_restart_at_us == 0 && !ble_client_is_connected());
  // Even an unusually late completion is still within the watchdog budget.
  s_host.scanning = false;
  check("camera seen again", camera_advert());
  run_for(125 * SECOND);
  connect_failed(BLE_HS_ETIMEOUT);
  run_for(600 * SECOND);
  check("125 s connection attempt that ends with an event",
        s_restart_at_us == 0 && s_host.host_resets == 0);
}

// The link vanishes after it was told to end. The next link must get the full
// time for its setup.
static void test_link_vanished_while_ending(void) {
  boot(true);
  camera_advert();
  connected();
  encryption_result(0);
  force_reconnect();
  s_link->linked = false;
  run_for(5 * SECOND);
  check("vanished link noticed by the retry",
        s_host.terminates == 2 && !ble_client_is_connected());
  run_for(100 * SECOND);
  s_host.scanning = false;
  check("camera seen again", camera_advert());
  connected();
  encryption_result(0);
  int terminates = s_host.terminates;
  run_for(30 * SECOND);
  check("next link not ended early", s_host.terminates == terminates);
}

// A successful round can start and finish between two scan checks.
static void test_scan_start_recovers(void) {
  boot(true);
  s_host.scan_rc = BLE_HS_ECONTROLLER;
  run_for(55 * SECOND);
  s_host.scan_rc = 0;
  run_for(6 * SECOND);
  check("scan start recovered", s_host.scanning);
  s_host.scan_rc = BLE_HS_ECONTROLLER;
  run_for(50 * SECOND);
  check("successful start cleared earlier failures", !s_restart_at_us);
  s_host.scan_rc = 0;
  run_for(60 * SECOND);
  check("scanning continues", s_host.scanning && !s_restart_at_us);
}

// ---- Two cameras ----

static bool camera_b_advert(void) {
  return advert(&CAMERA_B, SONY_ADV, sizeof(SONY_ADV));
}

static ble_camera_status_t first_status(void) {
  return ble_client_camera_status(0);
}

static ble_camera_status_t second_status(void) {
  return ble_client_camera_status(1);
}

// The camera that was just selected gets a link and answers.
static void answer_setup(void) {
  s_camera.mtu = 256;
  check("camera reply timer",
        ble_npl_callout_init(&s_camera.reply, NULL, camera_reply, s_link) == 0);
  connected();
  encryption_result(0);
  mtu_answered();
}

// Two paired cameras are allowed and the first one is connected.
static void start_first_of_two(void) {
  prepare_camera(256);
  add_bond(&CAMERA_B);
  s_cfg.max_cameras = 2;
  connect_camera();
}

static void start_two_cameras(void) {
  start_first_of_two();
  check("second camera selected", camera_b_advert());
  answer_setup();
  run_for(2 * SECOND);
  check("both cameras receive locations",
        first_status() == BLE_CAMERA_OK && second_status() == BLE_CAMERA_OK);
}

static void test_one_camera_allowed(void) {
  prepare_camera(256);
  add_bond(&CAMERA_B);
  connect_camera();
  int scans = s_host.scans;
  ble_client_set_pairing_window(true);
  run_for(600 * SECOND);
  check("no search with one camera allowed",
        s_host.scans == scans && !s_host.scanning);
  check("second camera not connected", !camera_b_advert());
  check("no second status", second_status() == BLE_CAMERA_OFF);
}

static void test_second_camera(void) {
  start_two_cameras();
  check("no search with both connected", !s_host.scanning);
  int scans = s_host.scans;
  run_for(60 * SECOND);
  check("no search while both stay", s_host.scans == scans);

  int first = s_links[0].camera.writes;
  int second = s_links[1].camera.writes;
  s_fix.second = 7;
  send_fix(NULL);
  run_for(SECOND);
  check("one position goes to both cameras",
        s_links[0].camera.writes == first + 1 &&
            s_links[1].camera.writes == second + 1 &&
            s_links[0].camera.last_second == 7 &&
            s_links[1].camera.last_second == 7);
  for (uint16_t handle = 1; handle <= 2; ++handle) {
    ON_LINK(handle);
    first = s_links[0].camera.writes;
    second = s_links[1].camera.writes;
    focus();
    run_for(SECOND);
    check("focus on either camera updates both",
          s_links[0].camera.writes == first + 1 &&
              s_links[1].camera.writes == second + 1);
  }
  check("a third camera does not fit",
        !advert(&CAMERA_C, SONY_ADV, sizeof(SONY_ADV)));
}

static void test_search_rate(void) {
  prepare_camera(256);
  add_bond(&CAMERA_B);
  s_cfg.max_cameras = 2;
  check("full rate without a camera", s_host.scan_pct == 90);
  camera_advert();
  connected();
  check("low rate during setup", s_host.scanning && s_host.scan_pct == 10);
  encryption_result(0);
  mtu_answered();
  run_for(8 * SECOND);
  check("full rate after setup", s_host.scanning && s_host.scan_pct == 90);
  run_for(30 * SECOND);
  check("low rate after 30 s", s_host.scanning && s_host.scan_pct == 10);
  check("connected camera is not connected again", !camera_advert());

  for (int i = 0; i < 12 * 360; ++i) {
    run_for(10 * SECOND);
    send_fix(NULL);
  }
  check("12 h with one camera switched off",
        s_host.scan_pct == 10 && first_status() == BLE_CAMERA_OK &&
            !s_restart_at_us && !s_host.host_resets && !s_host.terminates);

  link_lost();
  run_for(4 * SECOND);
  check("full rate once no camera is connected", s_host.scan_pct == 90);
  check("camera selected again", camera_advert());
  connected();
  check("low rate during setup right after a lost link",
        s_host.scanning && s_host.scan_pct == 10);
}

// All paired cameras are connected, so there is nothing to look for.
static void test_no_needless_search(void) {
  prepare_camera(256);
  s_cfg.max_cameras = 2;
  connect_camera();
  run_for(10 * SECOND);
  check("no search if no camera is missing", !s_host.scanning);
  ble_client_set_pairing_window(true);
  run_for(11 * SECOND);
  check("search while the pairing window is open", s_host.scanning);
  check("new camera connects next to the first", stranger_advert());
  connected();
  check("new camera pairs", s_host.pairings == 1 &&
        second_status() == BLE_CAMERA_PAIR);
  link_lost();
  ble_client_set_pairing_window(false);
  run_for(4 * SECOND);
  check("search ends with the pairing window", !s_host.scanning);
  check("first camera undisturbed", first_status() != BLE_CAMERA_OFF &&
        s_host.terminates == 0);
}

static void test_one_of_two_lost(uint16_t handle) {
  start_two_cameras();
  ble_camera_status_t (*other)(void) = handle == 1 ? second_status
                                                   : first_status;
  ble_camera_status_t (*lost)(void) = handle == 1 ? first_status
                                                  : second_status;
  s_link = &s_links[handle - 1];
  link_lost();
  check("lost camera reported", lost() == BLE_CAMERA_OFF);
  check("other camera keeps its link", other() == BLE_CAMERA_OK);
  check("search for the lost camera", s_host.scanning && s_host.scan_pct == 90);
  fake_camera_t *kept = &s_links[2 - handle].camera;
  int before = kept->writes;
  send_fix(NULL);
  run_for(SECOND);
  check("other camera still gets positions", kept->writes == before + 1);
  check("lost camera selected again",
        handle == 1 ? camera_advert() : camera_b_advert());
  answer_setup();
  run_for(2 * SECOND);
  check("both work again", first_status() == BLE_CAMERA_OK &&
        second_status() == BLE_CAMERA_OK && !s_host.scanning);
}

// One camera stops answering while a position is on its way.
static void test_one_of_two_stalls(void) {
  start_two_cameras();
  s_links[0].camera.silent = true;
  int before = s_links[1].camera.writes;
  for (int i = 0; i < 5; ++i) {
    send_fix(NULL);
    run_for(5 * SECOND);
  }
  check("stalled camera does not hold up the other",
        s_links[1].camera.writes == before + 5 &&
            second_status() == BLE_CAMERA_OK);
  check("stalled camera has one write outstanding",
        s_links[0].camera.outstanding == 1);
  check("stall is visible", first_status() == BLE_CAMERA_IDLE);

  start_two_cameras();
  s_links[1].camera.write_status = BLE_HS_ATT_ERR(0x9D);
  send_fix(NULL);
  run_for(SECOND);
  check("refusal concerns one camera", first_status() == BLE_CAMERA_OK &&
        second_status() == BLE_CAMERA_WAIT);
}

static void test_second_camera_unreachable(void) {
  start_first_of_two();
  run_for(40 * SECOND);
  check("second camera seen", camera_b_advert());
  run_for(10 * SECOND);
  connect_failed(BLE_HS_ETIMEOUT);
  check("failed attempt keeps the low rate",
        s_host.scanning && s_host.scan_pct == 10);
  check("no new attempt at once", !camera_b_advert());
  run_for(15 * SECOND);
  check("new attempt after 15 s", camera_b_advert());
  connect_failed(BLE_HS_ETIMEOUT);

  s_host.scanning = false;
  s_host.scan_rc = BLE_HS_ECONTROLLER;
  run_for(300 * SECOND);
  check("failing search does not cost the first camera its link",
        first_status() != BLE_CAMERA_OFF && !s_restart_at_us);
}

// The other camera lost its key and fails again every 15 s.
static void test_second_camera_key_failure(void) {
  start_first_of_two();
  run_for(40 * SECOND);
  for (int i = 0; i < 4; ++i) {
    check("camera without key tried", camera_b_advert());
    connected();
    encryption_result(BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING));
    link_lost();
    s_link = &s_links[0];
    run_for(4 * SECOND);
    check("failed encryption keeps the low rate",
          s_host.scanning && s_host.scan_pct == 10);
    run_for(11 * SECOND);
  }
  send_fix(NULL);
  run_for(SECOND);
  check("first camera undisturbed", first_status() == BLE_CAMERA_OK &&
        s_host.bonded_count == 2);
}

// NimBLE can encrypt or pair on one link at a time.
static void test_security_busy(void) {
  prepare_camera(256);
  add_bond(&CAMERA_B);
  s_cfg.max_cameras = 2;
  camera_advert();
  connected();
  check("second camera seen during encryption", camera_b_advert());
  connected();
  link_t *second = s_link;
  s_link = &s_links[0];
  s_camera.mtu = 0;
  encryption_result(0);
  int starts = s_host.security_starts;
  run_for(5 * SECOND);
  check("security retried on the second link",
        s_host.security_starts == starts + 1 && second->securing &&
            !s_host.terminates);
}

// The first pairing is allowed at any time, but only for one camera.
static void test_pair_one_at_a_time(void) {
  boot(true);
  s_cfg.max_cameras = 2;
  s_host.bonded_count = 0;
  s_host.peer_key_count = 0;
  check("first camera pairs outside the window", stranger_advert());
  connected();
  check("pairing", s_host.pairings == 1);
  run_for(SECOND);
  check("no search during the first pairing", !s_host.scanning);
  check("no second pairing outside the window",
        !advert(&CAMERA_B, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));

  boot(true);
  s_cfg.max_cameras = 2;
  s_host.bonded_count = 0;
  s_host.peer_key_count = 0;
  ble_client_set_pairing_window(true);
  check("first camera", stranger_advert());
  connected();
  check("second new camera waits",
        !advert(&CAMERA_B, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
  add_bond(&STRANGER);
  encryption_result(0);
  check("then it can pair",
        advert(&CAMERA_B, SONY_ADV_OPEN, sizeof(SONY_ADV_OPEN)));
}

static void test_camera_count_changed(void) {
  start_two_cameras();
  s_cfg.max_cameras = 1;
  run_for(11 * SECOND);
  check("second camera told to disconnect",
        s_links[1].terminating && !s_links[0].terminating);
  s_link = &s_links[1];
  link_lost();
  run_for(60 * SECOND);
  check("one camera left, no search", first_status() != BLE_CAMERA_OFF &&
        second_status() == BLE_CAMERA_OFF && !s_host.scanning);
  s_cfg.max_cameras = 2;
  run_for(11 * SECOND);
  check("search starts without a restart", s_host.scanning);
  check("second camera connects again", camera_b_advert());
}

static void test_forget_two(void) {
  start_two_cameras();
  check("forget accepted", ble_client_forget_cameras());
  run_for(SECOND);
  check("both links told to end",
        s_links[0].terminating && s_links[1].terminating);
  check("no camera accepts positions", !ble_client_send_location(&s_fix));
}

static void test_reset_with_two(void) {
  start_two_cameras();
  host_reset();
  check("reset ends both links", first_status() == BLE_CAMERA_OFF &&
        second_status() == BLE_CAMERA_OFF && s_host.scanning);

  start_two_cameras();
  s_links[0].linked = false; // NimBLE dropped it without an event.
  run_for(11 * SECOND);
  check("vanished link noticed next to a good one",
        first_status() == BLE_CAMERA_OFF && second_status() != BLE_CAMERA_OFF);
}

static void test_filter_lists(void) {
  boot(true);
  add_bond(&CAMERA_B);
  strcpy(s_cfg.camera_mac_prefix, "03:03,06:05:04"); // Reversed in ble_addr_t.
  check("MAC not in the list", !camera_b_advert());
  check("second MAC in the list", camera_advert());

  boot(true);
  ble_client_set_pairing_window(true);
  strcpy(s_cfg.camera_name_prefix, "ILCE-7, ZV-E1");
  run_for(11 * SECOND);
  const uint8_t other[] = "DSC-RX1";
  const uint8_t name[] = "ZV-E1";
  struct ble_hs_adv_fields fields = {
      .mfg_data = SONY_ADV_OPEN, .mfg_data_len = sizeof(SONY_ADV_OPEN),
      .name = other, .name_len = sizeof(other) - 1};
  check("name not in the list",
        !advert_report(&STRANGER, BLE_HCI_ADV_RPT_EVTYPE_ADV_IND, fields));
  fields.name = name;
  fields.name_len = sizeof(name) - 1;
  check("second name in the list",
        advert_report(&STRANGER, BLE_HCI_ADV_RPT_EVTYPE_ADV_IND, fields));
}

int main(void) {
  test_init_failures();
  test_adverts();
  test_scan_rounds();
  test_link();
  test_connect_failed();
  test_connect_dropped();
  test_answer_from_old_link();
  test_deadline_spans_rediscovery();
  test_setup_deadline();
  test_key_failure();
  test_key_failure_in_window(BLE_HS_HCI_ERR(BLE_ERR_PINKEY_MISSING));
  test_key_failure_in_window(BLE_HS_HCI_ERR(BLE_ERR_AUTH_FAIL));
  test_link_lost_while_encrypting();
  test_loss_per_camera();
  test_pairing_window();
  test_name_in_scan_response();
  test_bond_store_full();
  test_bond_without_key();
  test_first_pairing();
  test_bond_list_unreadable();
  test_partial_bond_recovery();
  test_identity_address();
  test_encryption_reported_but_off();
  test_all_zero_address();
  test_setup_interval();
  test_mtu_unanswered();
  test_camera_interval_request(BLE_GAP_EVENT_CONN_UPDATE_REQ);
  test_camera_interval_request(BLE_GAP_EVENT_L2CAP_UPDATE_REQ);
  test_interval_during_enable(false);
  test_interval_during_enable(true);
  test_leap_second();
  test_location_queue(23);
  test_location_queue(256);
  test_camera_stall(23);
  test_camera_stall(256);
  test_service_change(3, false);
  test_service_change(7, true);
  test_service_change_per_camera();
  test_interrupted_write();
  test_link_off_during_enable(DD30);
  test_link_off_during_enable(DD31);
  test_new_enable_before_old_reply();
  test_location_start_failures(256, false);
  test_location_start_failures(23, false);
  test_location_start_failures(23, true);
  test_transient_start_failures();
  test_optional_subscriptions();
  test_reenable_without_fix(false);
  test_reenable_without_fix(true);
  test_persistent_rejections(false);
  test_persistent_rejections(true);
  test_reenable_with_fix();
  test_controller_silent();
  test_controller_dead();
  test_connect_stuck();
  test_connect_retries();
  test_disconnect_stuck(false);
  test_disconnect_stuck(true);
  test_disconnect_late();
  test_link_vanished();
  test_scan_start_fails();
  test_scan_round_stuck();
  test_unexpected_link();
  test_unreported_link();
  test_forget();
  test_forget_again();
  test_host_reset_while_connected();
  test_no_false_restart();
  test_link_vanished_while_ending();
  test_scan_start_recovers();
  test_one_camera_allowed();
  test_second_camera();
  test_search_rate();
  test_no_needless_search();
  test_one_of_two_lost(1);
  test_one_of_two_lost(2);
  test_one_of_two_stalls();
  test_second_camera_unreachable();
  test_second_camera_key_failure();
  test_security_busy();
  test_pair_one_at_a_time();
  test_camera_count_changed();
  test_forget_two();
  test_reset_with_two();
  test_filter_lists();
  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
