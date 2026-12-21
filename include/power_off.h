#ifndef ALPHALOC_POWER_OFF_H
#define ALPHALOC_POWER_OFF_H

#include <stdbool.h>

#include "gps.h"

// Protects an empty battery. Restarts, so that Bluetooth, WiFi and all tasks are
// stopped. app_main() then calls power_off() instead of starting them.
void power_off_request(void) __attribute__((noreturn));
// True once after power_off_request().
bool power_off_requested(void);
// Switches off the GPS receiver, the display and the LED, then sleeps until the
// BOOT button is pressed. That starts AlphaLoc like a reset.
void power_off(const gps_config_t *gps_cfg) __attribute__((noreturn));

#endif
