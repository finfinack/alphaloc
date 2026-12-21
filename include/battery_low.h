#ifndef ALPHALOC_BATTERY_LOW_H
#define ALPHALOC_BATTERY_LOW_H

// Decides when the battery is empty. No ESP-IDF calls, so that it can be tested
// on the development machine, see test/host/test_battery_low.c.

#include <stdbool.h>
#include <stdint.h>

#include "battery.h"

// True if the reading shows a battery below ALPHALOC_BATTERY_OFF_MV.
bool battery_is_low(const battery_status_t *status);
// True once several readings in a row were low, since WiFi and Bluetooth pull
// the voltage down for a moment. Start with *low_readings = 0; it is above 0
// while the last known reading was low.
bool battery_low_confirmed(const battery_status_t *status,
                           uint8_t *low_readings);

#endif
