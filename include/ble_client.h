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
typedef enum {
  BLE_CAMERA_OFF = 0, // Not connected.
  BLE_CAMERA_PAIR,    // Connected but not bonded.
  // The link is being set up or the camera rejects locations.
  BLE_CAMERA_WAIT,
  BLE_CAMERA_IDLE, // Accepting locations, but there was nothing to send.
  // The camera accepted a location within about two send intervals.
  BLE_CAMERA_OK,
} ble_camera_status_t;

// From 0 to one less than app_config_t.max_cameras. A camera gets the lowest
// free number when it connects.
ble_camera_status_t ble_client_camera_status(unsigned camera);
// Paired devices, mostly cameras, and how many can be stored. A full store
// blocks pairing with a new camera.
void ble_client_get_bond_count(int *count, int *max);
// While the window is open, AlphaLoc pairs with new cameras. Otherwise it does so
// only if no device is paired. Closed at start.
void ble_client_set_pairing_window(bool open);
// Forgets all paired devices and ends the camera links. Returns false if the
// request could not be queued.
bool ble_client_forget_cameras(void);
// Sends to every camera that accepts locations. True means accepted for
// host-task dispatch for at least one of them, not delivered.
// While a write is outstanding only the newest fix waits for its answer.
// Disconnect or setup reset discards that pending fix.
bool ble_client_send_location(const gps_fix_t *fix);
int ble_client_gap_event_cb(struct ble_gap_event *event, void *arg);

#endif
