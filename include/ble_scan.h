#ifndef ALPHALOC_BLE_SCAN_H
#define ALPHALOC_BLE_SCAN_H

#include <stddef.h>
#include <stdint.h>

#define BLE_SCAN_DEFAULT_PCT 90U

typedef struct {
  uint8_t percent;
  uint16_t interval;
  uint16_t window;
} ble_scan_mode_t;

// NimBLE uses 0.625 ms units. Keep the original 30 ms per 100 ms low-power
// mode. All other modes have a 50 ms interval.
static const ble_scan_mode_t k_scan_modes[] = {
    {30, 160, 48}, {60, 80, 48}, {80, 80, 64}, {90, 80, 72}, {100, 80, 80}};

// Search for another camera while one is connected. Not a setting.
static const ble_scan_mode_t k_background_scan_mode = {10, 160, 16};

#define BLE_SCAN_MODE_COUNT (sizeof(k_scan_modes) / sizeof(k_scan_modes[0]))

static inline const ble_scan_mode_t *ble_scan_mode(uint32_t percent) {
  for (size_t i = 0; i < BLE_SCAN_MODE_COUNT; ++i) {
    if (k_scan_modes[i].percent == percent) {
      return &k_scan_modes[i];
    }
  }
  return NULL;
}

#endif
