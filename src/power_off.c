#include "power_off.h"

#ifndef ALPHALOC_BATTERY_MONITOR
#define ALPHALOC_BATTERY_MONITOR 0
#endif

#if ALPHALOC_BATTERY_MONITOR

#include <stdint.h>

#include "display.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "i2c_bus.h"
#include "soc/soc_caps.h"

#ifdef ALPHALOC_NEOPIXEL_PIN
#include "neopixel.h"
#endif

#define REQUEST_MAGIC 0xB0FFB0FFu
#define BOOT_BUTTON_PIN GPIO_NUM_0 // ESP32-S3

static const char *TAG = "power_off";
// Survives a restart, random after power-on.
static RTC_NOINIT_ATTR uint32_t s_request;

void power_off_request(void) {
  ESP_LOGW(TAG, "Battery empty: switching off");
  s_request = REQUEST_MAGIC;
  esp_restart();
}

bool power_off_requested(void) {
  bool requested = esp_reset_reason() == ESP_RST_SW && s_request == REQUEST_MAGIC;
  s_request = 0;
  return requested;
}

void power_off(const gps_config_t *gps_cfg) {
  gps_standby(gps_cfg);
#if ALPHALOC_DISPLAY
  display_panel_init(); // Leaves the panel off.
#endif
#ifdef ALPHALOC_NEOPIXEL_PIN
  // The LED keeps its last color otherwise.
  neopixel_init(ALPHALOC_NEOPIXEL_PIN, 0);
  neopixel_set_rgb(0, 0, 0);
#endif

#if SOC_PM_SUPPORT_EXT0_WAKEUP
  rtc_gpio_pulldown_dis(BOOT_BUTTON_PIN);
  rtc_gpio_pullup_en(BOOT_BUTTON_PIN);
  esp_err_t err = esp_sleep_enable_ext0_wakeup(BOOT_BUTTON_PIN, 0);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Only RESET or power wakes AlphaLoc: %s",
             esp_err_to_name(err));
  }
#endif
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
  gpio_deep_sleep_hold_en(); // For the GPS line, see gps_standby().
#endif
  esp_deep_sleep_start();
}

#endif
