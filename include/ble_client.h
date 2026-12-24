#ifndef ALPHALOC_BLE_CLIENT_H
#define ALPHALOC_BLE_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

#include "gps.h"
#include "config.h"

struct ble_gap_event;

typedef void (*ble_focus_cb_t)(void *ctx);

// False if NimBLE or a timer needed for camera delivery failed to start.
bool ble_client_init(const app_config_t *cfg);
void ble_client_set_focus_callback(ble_focus_cb_t cb, void *ctx);
bool ble_client_is_connected(void);
bool ble_client_is_bonded(void);
// False while the camera link is being set up or the camera rejects locations.
bool ble_client_is_accepting_location(void);
// True if the camera accepted a location within about two send intervals.
// Accepting but not delivered means there was nothing to send.
bool ble_client_location_delivered(void);
// Paired devices, mostly cameras, and how many can be stored. A full store
// blocks pairing with a new camera.
void ble_client_get_bond_count(int *count, int *max);
// While the window is open, AlphaLoc pairs with new cameras. Otherwise it does so
// only if no device is paired. Closed at start.
void ble_client_set_pairing_window(bool open);
// Forgets all paired devices and ends the camera link. Returns false if the
// request could not be queued.
bool ble_client_forget_cameras(void);
// True means accepted for host-task dispatch, not delivered to the camera.
// While a write is outstanding only the newest fix waits for its answer.
// Disconnect or setup reset discards that pending fix.
bool ble_client_send_location(const gps_fix_t *fix);
int ble_client_gap_event_cb(struct ble_gap_event *event, void *arg);

#endif
