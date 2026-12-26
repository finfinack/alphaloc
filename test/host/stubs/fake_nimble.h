// Stands in for NimBLE, FreeRTOS and ESP-IDF in the host test of ble_client.c.
// Only what ble_client.c uses. Numbers are those of the real headers. The test
// file defines the functions.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

// ---- sdkconfig and syscfg ----
#define CONFIG_ESP_TASK_WDT_INIT 1
#define CONFIG_ESP_TASK_WDT_PANIC 1
#define MYNEWT_VAL(x) MYNEWT_VAL_##x
#define MYNEWT_VAL_BLE_RESTART_PAIR 0
#define MYNEWT_VAL_BLE_EXT_ADV 0
#define MYNEWT_VAL_BLE_STORE_MAX_BONDS 3

// ---- ESP-IDF ----
void esp_restart(void);
#define RTC_NOINIT_ATTR
typedef void *esp_task_wdt_user_handle_t;
esp_err_t esp_task_wdt_add_user(const char *name,
                                esp_task_wdt_user_handle_t *handle);
esp_err_t esp_task_wdt_reset_user(esp_task_wdt_user_handle_t handle);

// ---- FreeRTOS ----
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(lock) ((void)(lock))
#define portEXIT_CRITICAL(lock) ((void)(lock))

// ---- NimBLE: errors ----
#define BLE_HS_CONN_HANDLE_NONE 0xffff
#define BLE_HS_EALREADY 2
#define BLE_HS_EINVAL 3
#define BLE_HS_EMSGSIZE 4
#define BLE_HS_ENOENT 5
#define BLE_HS_ENOMEM 6
#define BLE_HS_ENOTCONN 7
#define BLE_HS_ENOTSUP 8
#define BLE_HS_ECONTROLLER 12
#define BLE_HS_ETIMEOUT 13
#define BLE_HS_EDONE 14
#define BLE_HS_EBUSY 15
#define BLE_HS_ENOTSYNCED 22
#define BLE_HS_ERR_ATT_BASE 0x100
#define BLE_HS_ATT_ERR(x) ((x) ? BLE_HS_ERR_ATT_BASE + (x) : 0)
#define BLE_HS_ERR_HCI_BASE 0x200
#define BLE_HS_HCI_ERR(x) ((x) ? BLE_HS_ERR_HCI_BASE + (x) : 0)
enum {
  BLE_ERR_AUTH_FAIL = 0x05,
  BLE_ERR_PINKEY_MISSING = 0x06,
  BLE_ERR_CONN_SPVN_TMO = 0x08,
  BLE_ERR_REM_USER_CONN_TERM = 0x13,
  BLE_ERR_CONN_TERM_LOCAL = 0x16,
  BLE_ERR_LMP_LL_RSP_TMO = 0x22,
  BLE_ERR_CONN_ESTABLISHMENT = 0x3e,
};

// ---- NimBLE: addresses and UUIDs ----
typedef struct {
  uint8_t type;
  uint8_t val[6];
} ble_addr_t;

// As NimBLE: the all-zero public address stands for "any address".
#define BLE_ADDR_ANY (&(ble_addr_t){0, {0, 0, 0, 0, 0, 0}})
static inline int ble_addr_cmp(const ble_addr_t *a, const ble_addr_t *b) {
  int type_diff = a->type - b->type;
  return type_diff != 0 ? type_diff : memcmp(a->val, b->val, sizeof(a->val));
}

#define BLE_UUID_TYPE_16 16
#define BLE_UUID_TYPE_128 128
typedef struct {
  uint8_t type;
} ble_uuid_t;
typedef struct {
  ble_uuid_t u;
  uint16_t value;
} ble_uuid16_t;
typedef struct {
  ble_uuid_t u;
  uint8_t value[16];
} ble_uuid128_t;
typedef union {
  ble_uuid_t u;
  ble_uuid16_t u16;
  ble_uuid128_t u128;
} ble_uuid_any_t;
int ble_uuid_cmp(const ble_uuid_t *a, const ble_uuid_t *b);
#define BLE_GATT_DSC_CLT_CFG_UUID16 0x2902

// ---- NimBLE: GATT client ----
struct os_mbuf {
  uint8_t *om_data;
  uint16_t om_len;
  uint8_t buf[512]; // A real mbuf is a chain. Here the data is in one piece.
};
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len);
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len,
                        uint16_t *out_len);

struct ble_gatt_error {
  uint16_t status;
  uint16_t att_handle;
};
struct ble_gatt_attr {
  uint16_t handle;
  uint16_t offset;
  struct os_mbuf *om;
};
struct ble_gatt_svc {
  uint16_t start_handle;
  uint16_t end_handle;
  ble_uuid_any_t uuid;
};
struct ble_gatt_chr {
  uint16_t def_handle;
  uint16_t val_handle;
  uint8_t properties;
  ble_uuid_any_t uuid;
};
struct ble_gatt_dsc {
  uint16_t handle;
  ble_uuid_any_t uuid;
};
typedef int ble_gatt_mtu_fn(uint16_t conn_handle,
                            const struct ble_gatt_error *error, uint16_t mtu,
                            void *arg);
typedef int ble_gatt_disc_svc_fn(uint16_t conn_handle,
                                 const struct ble_gatt_error *error,
                                 const struct ble_gatt_svc *service, void *arg);
typedef int ble_gatt_chr_fn(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            const struct ble_gatt_chr *chr, void *arg);
typedef int ble_gatt_dsc_fn(uint16_t conn_handle,
                            const struct ble_gatt_error *error,
                            uint16_t chr_val_handle,
                            const struct ble_gatt_dsc *dsc, void *arg);
typedef int ble_gatt_attr_fn(uint16_t conn_handle,
                             const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr, void *arg);
int ble_gattc_exchange_mtu(uint16_t conn_handle, ble_gatt_mtu_fn *cb,
                           void *cb_arg);
int ble_gattc_disc_all_svcs(uint16_t conn_handle, ble_gatt_disc_svc_fn *cb,
                            void *cb_arg);
int ble_gattc_disc_svc_by_uuid(uint16_t conn_handle, const ble_uuid_t *uuid,
                               ble_gatt_disc_svc_fn *cb, void *cb_arg);
int ble_gattc_disc_all_chrs(uint16_t conn_handle, uint16_t start_handle,
                            uint16_t end_handle, ble_gatt_chr_fn *cb,
                            void *cb_arg);
int ble_gattc_disc_all_dscs(uint16_t conn_handle, uint16_t start_handle,
                            uint16_t end_handle, ble_gatt_dsc_fn *cb,
                            void *cb_arg);
int ble_gattc_read(uint16_t conn_handle, uint16_t attr_handle,
                   ble_gatt_attr_fn *cb, void *cb_arg);
int ble_gattc_write_flat(uint16_t conn_handle, uint16_t attr_handle,
                         const void *data, uint16_t data_len,
                         ble_gatt_attr_fn *cb, void *cb_arg);
int ble_gattc_write_long(uint16_t conn_handle, uint16_t attr_handle,
                         uint16_t offset, struct os_mbuf *om,
                         ble_gatt_attr_fn *cb, void *cb_arg);
uint16_t ble_att_mtu(uint16_t conn_handle);

// ---- NimBLE: GAP ----
struct ble_hs_adv_fields {
  const uint8_t *name;
  uint8_t name_len;
  const uint8_t *mfg_data;
  uint8_t mfg_data_len;
};
int ble_hs_adv_parse_fields(struct ble_hs_adv_fields *fields,
                            const uint8_t *src, uint8_t src_len);

#define BLE_GAP_ROLE_MASTER 0
#define BLE_GAP_ROLE_SLAVE 1
struct ble_gap_sec_state {
  unsigned encrypted : 1;
  unsigned authenticated : 1;
  unsigned bonded : 1;
};
struct ble_gap_conn_desc {
  struct ble_gap_sec_state sec_state;
  ble_addr_t our_id_addr;
  ble_addr_t peer_id_addr;
  ble_addr_t our_ota_addr;
  ble_addr_t peer_ota_addr;
  uint16_t conn_handle;
  uint8_t role;
  uint16_t conn_itvl;
};
// Legacy advertising report types.
#define BLE_HCI_ADV_RPT_EVTYPE_ADV_IND 0
#define BLE_HCI_ADV_RPT_EVTYPE_SCAN_IND 2
#define BLE_HCI_ADV_RPT_EVTYPE_NONCONN_IND 3
#define BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP 4
struct ble_gap_disc_desc {
  uint8_t event_type;
  uint8_t length_data;
  ble_addr_t addr;
  int8_t rssi;
  const uint8_t *data;
};
struct ble_gap_disc_params {
  uint16_t itvl;
  uint16_t window;
  uint8_t filter_policy;
  uint8_t limited : 1;
  uint8_t passive : 1;
  uint8_t filter_duplicates : 1;
};
#define BLE_GAP_CONN_ITVL_MS(t) ((t) * 1000 / 1250)
#define BLE_GAP_INITIAL_CONN_ITVL_MIN BLE_GAP_CONN_ITVL_MS(30)
#define BLE_GAP_INITIAL_CONN_ITVL_MAX BLE_GAP_CONN_ITVL_MS(50)
#define BLE_GAP_INITIAL_CONN_LATENCY 0
#define BLE_GAP_INITIAL_SUPERVISION_TIMEOUT 0x0100
#define BLE_GAP_INITIAL_CONN_MIN_CE_LEN 0
#define BLE_GAP_INITIAL_CONN_MAX_CE_LEN 0
struct ble_gap_conn_params {
  uint16_t scan_itvl;
  uint16_t scan_window;
  uint16_t itvl_min;
  uint16_t itvl_max;
  uint16_t latency;
  uint16_t supervision_timeout;
  uint16_t min_ce_len;
  uint16_t max_ce_len;
};
struct ble_gap_upd_params {
  uint16_t itvl_min;
  uint16_t itvl_max;
  uint16_t latency;
  uint16_t supervision_timeout;
  uint16_t min_ce_len;
  uint16_t max_ce_len;
};

#define BLE_GAP_EVENT_CONNECT 0
#define BLE_GAP_EVENT_DISCONNECT 1
#define BLE_GAP_EVENT_CONN_UPDATE 3
#define BLE_GAP_EVENT_CONN_UPDATE_REQ 4
#define BLE_GAP_EVENT_L2CAP_UPDATE_REQ 5
#define BLE_GAP_EVENT_TERM_FAILURE 6
#define BLE_GAP_EVENT_DISC 7
#define BLE_GAP_EVENT_DISC_COMPLETE 8
#define BLE_GAP_EVENT_ENC_CHANGE 10
#define BLE_GAP_EVENT_NOTIFY_RX 12
#define BLE_GAP_EVENT_REPEAT_PAIRING 17
#define BLE_GAP_REPEAT_PAIRING_RETRY 1
#define BLE_GAP_REPEAT_PAIRING_IGNORE 2
struct ble_gap_event {
  uint8_t type;
  union {
    struct {
      int status;
      uint16_t conn_handle;
    } connect;
    struct {
      int reason;
      struct ble_gap_conn_desc conn;
    } disconnect;
    struct {
      int status;
      uint16_t conn_handle;
    } term_failure;
    struct {
      int status;
      uint16_t conn_handle;
    } conn_update;
    struct {
      uint16_t conn_handle;
    } conn_update_req;
    struct ble_gap_disc_desc disc;
    struct {
      int reason;
    } disc_complete;
    struct {
      int status;
      uint16_t conn_handle;
    } enc_change;
    struct {
      struct os_mbuf *om;
      uint16_t attr_handle;
      uint16_t conn_handle;
      uint8_t indication : 1;
    } notify_rx;
    struct {
      uint16_t conn_handle;
    } repeat_pairing;
  };
};
typedef int ble_gap_event_fn(struct ble_gap_event *event, void *arg);
int ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms,
                 const struct ble_gap_disc_params *params, ble_gap_event_fn *cb,
                 void *cb_arg);
int ble_gap_disc_cancel(void);
int ble_gap_disc_active(void);
int ble_gap_connect(uint8_t own_addr_type, const ble_addr_t *peer_addr,
                    int32_t duration_ms,
                    const struct ble_gap_conn_params *params,
                    ble_gap_event_fn *cb, void *cb_arg);
int ble_gap_conn_active(void);
int ble_gap_update_params(uint16_t conn_handle,
                          const struct ble_gap_upd_params *params);
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason);
// out_desc may be NULL, as in NimBLE.
int ble_gap_conn_find(uint16_t handle, struct ble_gap_conn_desc *out_desc);
int ble_gap_conn_find_by_addr(const ble_addr_t *addr,
                              struct ble_gap_conn_desc *out_desc);
int ble_gap_security_initiate(uint16_t conn_handle);
int ble_gap_pair_initiate(uint16_t conn_handle);

// ---- NimBLE: host and store ----
#define BLE_HS_IO_NO_INPUT_OUTPUT 3
#define BLE_SM_PAIR_KEY_DIST_ENC 1
#define BLE_SM_PAIR_KEY_DIST_ID 2
struct ble_hs_cfg {
  void (*sync_cb)(void);
  void (*reset_cb)(int reason);
  unsigned sm_bonding : 1;
  unsigned sm_mitm : 1;
  unsigned sm_sc : 1;
  uint8_t sm_io_cap;
  uint8_t sm_our_key_dist;
  uint8_t sm_their_key_dist;
};
extern struct ble_hs_cfg ble_hs_cfg;
int ble_hs_synced(void);
void ble_hs_sched_reset(int reason);
int ble_hs_id_infer_auto(int privacy, uint8_t *out_addr_type);
int ble_store_util_bonded_peers(ble_addr_t *out_peer_id_addrs,
                                int *out_num_peers, int max_peers);

// A key record of the bond store. Only the fields that ble_client.c reads.
struct ble_store_key_sec {
  ble_addr_t peer_addr;
  uint8_t idx;
};
struct ble_store_value_sec {
  ble_addr_t peer_addr;
  unsigned ltk_present : 1;
  unsigned sc : 1;
};
int ble_store_read_peer_sec(const struct ble_store_key_sec *key_sec,
                            struct ble_store_value_sec *value_sec);
void ble_svc_gap_init(void);
void ble_svc_gatt_init(void);
int ble_svc_gap_device_name_set(const char *name);

// ---- NimBLE: port ----
struct ble_npl_event {
  void *arg;
};
static inline void *ble_npl_event_get_arg(struct ble_npl_event *event) {
  return event->arg;
}
struct ble_npl_eventq;
typedef void ble_npl_event_fn(struct ble_npl_event *event);
typedef uint32_t ble_npl_time_t;
// The test keeps a list of all callouts and fires those that are due.
struct ble_npl_callout {
  ble_npl_event_fn *fn;
  void *arg;
  int64_t due_us;
  bool armed;
};
int ble_npl_callout_init(struct ble_npl_callout *callout,
                         struct ble_npl_eventq *queue, ble_npl_event_fn *fn,
                         void *arg);
int ble_npl_callout_reset(struct ble_npl_callout *callout, ble_npl_time_t ticks);
void ble_npl_callout_stop(struct ble_npl_callout *callout);
// One tick is one millisecond here.
static inline ble_npl_time_t ble_npl_time_ms_to_ticks32(uint32_t ms) {
  return ms;
}
esp_err_t nimble_port_init(void);
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void);
void nimble_port_run(void);
void nimble_port_freertos_init(void (*host_task)(void *param));
void nimble_port_freertos_deinit(void);
