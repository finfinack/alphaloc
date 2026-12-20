#include "battery.h"

#include <string.h>

#ifndef ALPHALOC_BATTERY_MONITOR
#define ALPHALOC_BATTERY_MONITOR 0
#endif
#ifndef ALPHALOC_VERBOSE
#define ALPHALOC_VERBOSE 0
#endif

#if ALPHALOC_BATTERY_MONITOR

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "i2c_bus.h"

static const char *TAG = "battery";

static battery_status_t s_status;
static bool s_inited = false;
static bool s_lc709203f_inited = false;
static SemaphoreHandle_t s_status_mutex = NULL;
static i2c_master_dev_handle_t s_max17048;
static i2c_master_dev_handle_t s_lc709203f;

#define I2C_MASTER_FREQ_HZ 100000
#define I2C_MASTER_TIMEOUT_MS 100

// A battery does not exceed 4.2 V by itself. A higher voltage is the charger's:
// 4.24 to 4.27 V were measured on USB without a battery.
#define MAX_CELL_VOLTAGE 4.21f
#define MAX_CHARGER_VOLTAGE 4.5f

// Below this, a battery is not quite full.
#define FULL_CELL_VOLTAGE 4.15f

#define MAX17048_ADDR 0x36
#define LC709203F_ADDR 0x0B

#ifndef ALPHALOC_LC709203F_APA
// Type-01 LiPo adjustment for a nominal 500 mAh pack.
#define ALPHALOC_LC709203F_APA 0x10
#endif
#if ALPHALOC_LC709203F_APA < 0 || ALPHALOC_LC709203F_APA > 0xFF
#error "ALPHALOC_LC709203F_APA must fit in one byte"
#endif

static bool max17048_read_reg16(uint8_t reg, uint16_t *out) {
  uint8_t data[2] = {0};
  esp_err_t err = i2c_master_transmit_receive(
      s_max17048, &reg, 1, data, sizeof(data), I2C_MASTER_TIMEOUT_MS);
  if (err != ESP_OK) {
    return false;
  }
  *out = ((uint16_t)data[0] << 8) | data[1];
  return true;
}

// Makes the gauge estimate the charge again from the present voltage.
static bool max17048_quick_start(void) {
  const uint8_t cmd[] = {0x06, 0x40, 0x00};
  return i2c_master_transmit(s_max17048, cmd, sizeof(cmd),
                             I2C_MASTER_TIMEOUT_MS) == ESP_OK;
}

static bool read_max17048(float *out_voltage, float *out_percent) {
  uint16_t vcell = 0;
  uint16_t soc = 0;
  if (!max17048_read_reg16(0x02, &vcell)) {
    return false;
  }
  if (!max17048_read_reg16(0x04, &soc)) {
    return false;
  }

  float voltage = (float)vcell * 0.000078125f;
  float percent = (float)soc / 256.0f;
  // A battery connected while on USB keeps the estimate made from the charger's
  // higher voltage, and the gauge takes hours to correct it.
  if (percent > 100.0f && voltage < FULL_CELL_VOLTAGE) {
    ESP_LOGI(TAG, "Restarting the charge estimate: %.0f%% at %.2fV",
             (double)percent, (double)voltage);
    if (!max17048_quick_start()) {
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (!max17048_read_reg16(0x04, &soc)) {
      return false;
    }
    percent = (float)soc / 256.0f;
  }
  *out_voltage = voltage;
  *out_percent = percent;
  return true;
}

static uint8_t lc709203f_crc8(const uint8_t *data, size_t len) {
  uint8_t crc = 0;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (unsigned bit = 0; bit < 8; ++bit) {
      bool high_bit = (crc & 0x80) != 0;
      crc <<= 1;
      if (high_bit) {
        crc ^= 0x07;
      }
    }
  }
  return crc;
}

static bool lc709203f_read_reg16(uint8_t reg, uint16_t *out) {
  uint8_t packet[6] = {LC709203F_ADDR << 1, reg,
                       (LC709203F_ADDR << 1) | 1, 0, 0, 0};
  esp_err_t err = i2c_master_transmit_receive(
      s_lc709203f, &reg, 1, packet + 3, 3, I2C_MASTER_TIMEOUT_MS);
  if (err != ESP_OK) {
    return false;
  }
  if (lc709203f_crc8(packet, 5) != packet[5]) {
    ESP_LOGW(TAG, "LC709203F CRC mismatch at register 0x%02x", reg);
    return false;
  }
  *out = (uint16_t)packet[3] | ((uint16_t)packet[4] << 8);
  return true;
}

static bool lc709203f_write_reg16(uint8_t reg, uint16_t value) {
  uint8_t packet[5] = {LC709203F_ADDR << 1, reg,
                       (uint8_t)value, (uint8_t)(value >> 8), 0};
  packet[4] = lc709203f_crc8(packet, 4);
  return i2c_master_transmit(s_lc709203f, packet + 1, 4,
                             I2C_MASTER_TIMEOUT_MS) == ESP_OK;
}

static bool init_lc709203f(void) {
  if (!lc709203f_write_reg16(0x15, 0x0001)) {
    // A sleeping gauge can NACK the transaction that wakes it (TWU <= 400 us).
    // Include a full delay tick; a 1 ms delay rounds to zero at 100 Hz.
    vTaskDelay(pdMS_TO_TICKS(10) + 1);
    if (!lc709203f_write_reg16(0x15, 0x0001)) {
      return false;
    }
  }
  // Select the standard 3.7 V / 4.2 V LiPo profile; allow its reset to finish.
  if (!lc709203f_write_reg16(0x12, 0x0001)) {
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(100));
  if (!lc709203f_write_reg16(0x15, 0x0001) ||
      !lc709203f_write_reg16(0x0B, ALPHALOC_LC709203F_APA) ||
      // Feather has no battery thermistor. Assume 25 C via I2C temperature mode.
      !lc709203f_write_reg16(0x16, 0x0000) ||
      !lc709203f_write_reg16(0x08, 0x0BA6) ||
      !lc709203f_write_reg16(0x07, 0xAA55)) {
    ESP_LOGW(TAG, "LC709203F initialization failed");
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(100));
  return true;
}

static bool read_lc709203f(float *out_voltage, float *out_percent) {
  if (!s_lc709203f_inited) {
    if (!init_lc709203f()) {
      return false;
    }
    s_lc709203f_inited = true;
  }
  uint16_t vcell = 0;
  uint16_t soc = 0;
  if (!lc709203f_read_reg16(0x09, &vcell) ||
      !lc709203f_read_reg16(0x0D, &soc) || soc > 100) {
    s_lc709203f_inited = false;
    return false;
  }

  float voltage = (float)vcell * 0.001f;
  float percent = (float)soc;
  *out_voltage = voltage;
  *out_percent = percent;
  return true;
}

static void update_status(battery_monitor_t monitor, float voltage,
                          float percent, bool valid) {
  if (s_status_mutex &&
      xSemaphoreTake(s_status_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
    return;
  }
  s_status.valid = valid;
  s_status.usb_power = !valid && voltage > MAX_CELL_VOLTAGE;
  s_status.voltage_v = voltage;
  s_status.percent = percent;
  s_status.monitor = monitor;
  s_status.last_update_us = esp_timer_get_time();
  if (s_status_mutex) {
    xSemaphoreGive(s_status_mutex);
  }
}

// Does nothing if an earlier attempt already added the device.
static bool add_device(i2c_master_bus_handle_t bus, uint8_t addr,
                       i2c_master_dev_handle_t *dev) {
  if (*dev != NULL) {
    return true;
  }
  i2c_device_config_t cfg = {
      .dev_addr_length = I2C_ADDR_BIT_LEN_7,
      .device_address = addr,
      .scl_speed_hz = I2C_MASTER_FREQ_HZ,
  };
  return i2c_master_bus_add_device(bus, &cfg, dev) == ESP_OK;
}

bool battery_init(void) {
  if (s_inited) {
    return true;
  }

  memset(&s_status, 0, sizeof(s_status));
  if (s_status_mutex == NULL) {
    s_status_mutex = xSemaphoreCreateMutex();
  }
  if (s_status_mutex == NULL) {
    ESP_LOGW(TAG, "Battery status mutex allocation failed");
    return false;
  }
  i2c_master_bus_handle_t bus = i2c_bus_get();
  if (bus == NULL || !add_device(bus, MAX17048_ADDR, &s_max17048) ||
      !add_device(bus, LC709203F_ADDR, &s_lc709203f)) {
    ESP_LOGW(TAG, "Battery gauge setup failed");
    return false;
  }

  s_inited = true;
  return true;
}

bool battery_read_now(void) {
  if (!s_inited && !battery_init()) {
    return false;
  }

#ifdef ALPHALOC_BATTERY_I2C_POWER_PIN
  esp_err_t err = i2c_bus_set_power(true);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Battery I2C power enable failed: %s", esp_err_to_name(err));
    s_lc709203f_inited = false;
    update_status(BATTERY_MONITOR_NONE, 0.0f, 0.0f, false);
    return false;
  }
  vTaskDelay(pdMS_TO_TICKS(10) + 1);
#endif

  float voltage = 0.0f;
  float percent = 0.0f;
  battery_monitor_t monitor = BATTERY_MONITOR_NONE;
  if (read_max17048(&voltage, &percent)) {
    monitor = BATTERY_MONITOR_MAX17048;
  } else if (read_lc709203f(&voltage, &percent)) {
    monitor = BATTERY_MONITOR_LC709203F;
  }

  // Reject zero or implausible cell voltages, including unpowered gauges.
  bool valid = monitor != BATTERY_MONITOR_NONE &&
               voltage >= 2.5f && voltage <= MAX_CHARGER_VOLTAGE;
#ifdef ALPHALOC_BATTERY_I2C_POWER_PIN
  err = i2c_bus_set_power(false);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Battery I2C power disable failed: %s", esp_err_to_name(err));
    valid = false;
  }
#endif
  if (!valid) {
    s_lc709203f_inited = false;
    update_status(BATTERY_MONITOR_NONE, 0.0f, 0.0f, false);
#if ALPHALOC_VERBOSE
    ESP_LOGI(TAG, "Battery reading unavailable");
#endif
    return false;
  }
  if (voltage > MAX_CELL_VOLTAGE) {
    update_status(monitor, voltage, 0.0f, false);
#if ALPHALOC_VERBOSE
    ESP_LOGI(TAG, "On USB power: %.2fV", (double)voltage);
#endif
    return false;
  }
  if (percent > 100.0f) {
    percent = 100.0f; // A full gauge can report slightly more.
  }
  update_status(monitor, voltage, percent, true);
#if ALPHALOC_VERBOSE
  ESP_LOGI(TAG, "Battery %s: %.2fV %.0f%%",
           monitor == BATTERY_MONITOR_MAX17048 ? "MAX17048" : "LC709203F",
           (double)voltage, (double)percent);
#endif
  return true;
}

bool battery_get_status(battery_status_t *out) {
  if (!out) {
    return false;
  }
  if (s_status_mutex &&
      xSemaphoreTake(s_status_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
    return false;
  }
  *out = s_status;
  bool valid = s_status.valid;
  if (s_status_mutex) {
    xSemaphoreGive(s_status_mutex);
  }
  return valid;
}

#else

bool battery_init(void) { return false; }
bool battery_read_now(void) { return false; }
bool battery_get_status(battery_status_t *out) {
  if (out) {
    memset(out, 0, sizeof(*out));
  }
  return false;
}

#endif
