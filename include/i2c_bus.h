#ifndef ALPHALOC_I2C_BUS_H
#define ALPHALOC_I2C_BUS_H

#include <stdbool.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

// The I2C bus shared by the battery gauge and the SSD1315 display. Uses the
// ALPHALOC_BATTERY_* pins.

// Call once, before the tasks that use the bus start.
esp_err_t i2c_bus_init(void);
// NULL if i2c_bus_init() failed or was not called.
i2c_master_bus_handle_t i2c_bus_get(void);
// Switches the sensor supply (ALPHALOC_BATTERY_I2C_POWER_PIN). It also feeds the
// bus pull-ups, so it stays on when a display shares the bus.
esp_err_t i2c_bus_set_power(bool on);

#endif
