#include "i2c_bus.h"

#ifndef ALPHALOC_BATTERY_MONITOR
#define ALPHALOC_BATTERY_MONITOR 0
#endif
#ifndef ALPHALOC_DISPLAY_SSD1315
#define ALPHALOC_DISPLAY_SSD1315 0
#endif

#if ALPHALOC_BATTERY_MONITOR || ALPHALOC_DISPLAY_SSD1315

#include "driver/gpio.h"
#include "esp_log.h"

#ifndef ALPHALOC_BATTERY_I2C_PORT
#define ALPHALOC_BATTERY_I2C_PORT 0
#endif
#ifndef ALPHALOC_BATTERY_SDA_PIN
#error "ALPHALOC_BATTERY_SDA_PIN must be set via build_flags when the battery monitor or the I2C display is enabled"
#endif
#ifndef ALPHALOC_BATTERY_SCL_PIN
#error "ALPHALOC_BATTERY_SCL_PIN must be set via build_flags when the battery monitor or the I2C display is enabled"
#endif

static const char *TAG = "i2c_bus";
static i2c_master_bus_handle_t s_bus;

esp_err_t i2c_bus_set_power(bool on) {
#ifdef ALPHALOC_BATTERY_I2C_POWER_PIN
  return gpio_set_level(ALPHALOC_BATTERY_I2C_POWER_PIN,
                        on || ALPHALOC_DISPLAY_SSD1315);
#else
  (void)on;
  return ESP_OK;
#endif
}

esp_err_t i2c_bus_init(void) {
  if (s_bus != NULL) {
    return ESP_OK;
  }
  esp_err_t err;
#ifdef ALPHALOC_BATTERY_I2C_POWER_PIN
  gpio_config_t pwr_cfg = {
      .pin_bit_mask = 1ULL << ALPHALOC_BATTERY_I2C_POWER_PIN,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  err = gpio_config(&pwr_cfg);
  if (err == ESP_OK) {
    err = i2c_bus_set_power(false);
  }
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "I2C power config failed: %s", esp_err_to_name(err));
    return err;
  }
#endif

  i2c_master_bus_config_t cfg = {
      .i2c_port = ALPHALOC_BATTERY_I2C_PORT,
      .sda_io_num = ALPHALOC_BATTERY_SDA_PIN,
      .scl_io_num = ALPHALOC_BATTERY_SCL_PIN,
      .clk_source = I2C_CLK_SRC_DEFAULT,
      .glitch_ignore_cnt = 7,
      .flags.enable_internal_pullup = true,
  };
  err = i2c_new_master_bus(&cfg, &s_bus);
  if (err != ESP_OK) {
    s_bus = NULL;
    ESP_LOGW(TAG, "I2C bus init failed: %s", esp_err_to_name(err));
  }
  return err;
}

i2c_master_bus_handle_t i2c_bus_get(void) { return s_bus; }

#else

esp_err_t i2c_bus_init(void) { return ESP_ERR_NOT_SUPPORTED; }
i2c_master_bus_handle_t i2c_bus_get(void) { return NULL; }
esp_err_t i2c_bus_set_power(bool on) {
  (void)on;
  return ESP_ERR_NOT_SUPPORTED;
}

#endif
