#include "battery_low.h"

// Discharging a lithium cell further gives little and can damage it. 0 never
// switches off.
#ifndef ALPHALOC_BATTERY_OFF_MV
#define ALPHALOC_BATTERY_OFF_MV 3400
#endif
#if ALPHALOC_BATTERY_OFF_MV < 0 || ALPHALOC_BATTERY_OFF_MV > 3700
#error "ALPHALOC_BATTERY_OFF_MV must be 0 to 3700"
#endif

#define LOW_READINGS 3

bool battery_is_low(const battery_status_t *status) {
  return status->valid &&
         status->voltage_v < (float)ALPHALOC_BATTERY_OFF_MV / 1000.0f;
}

bool battery_low_confirmed(const battery_status_t *status,
                           uint8_t *low_readings) {
  if (battery_is_low(status)) {
    if (*low_readings < LOW_READINGS) {
      ++*low_readings;
    }
  } else if (status->valid || status->usb_power) {
    *low_readings = 0;
  }
  // A failed reading says nothing about the battery.
  return *low_readings >= LOW_READINGS;
}
