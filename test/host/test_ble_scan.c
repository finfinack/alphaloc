#include <assert.h>

#include "ble_scan.h"

int main(void) {
  const unsigned choices[] = {30, 60, 80, 90, 100};
  assert(BLE_SCAN_DEFAULT_PCT == 90);
  assert(BLE_SCAN_MODE_COUNT == sizeof(choices) / sizeof(choices[0]));
  for (size_t i = 0; i < BLE_SCAN_MODE_COUNT; ++i) {
    const ble_scan_mode_t *mode = ble_scan_mode(choices[i]);
    assert(mode == &k_scan_modes[i]);
    assert(mode->interval == (choices[i] == 30 ? 160 : 80));
    assert(mode->window * 100U == mode->interval * choices[i]);
  }
  // The slow search for a second camera is not a choice.
  assert(k_background_scan_mode.window * 100U ==
         k_background_scan_mode.interval * 10U);
  assert(!ble_scan_mode(k_background_scan_mode.percent));
  assert(!ble_scan_mode(0));
  assert(!ble_scan_mode(50));
  assert(!ble_scan_mode(99));
  assert(!ble_scan_mode(101));
  assert(!ble_scan_mode(256 + 90));
  return 0;
}
