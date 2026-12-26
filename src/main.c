#include <stdatomic.h>
#include <string.h>

#include "ble_client.h"
#include "buttons.h"
#include "config.h"
#include "display.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#if CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "nvs_flash.h"

#ifndef ALPHALOC_BATTERY_MONITOR
#define ALPHALOC_BATTERY_MONITOR 0
#endif

#if ALPHALOC_BATTERY_MONITOR
#include "battery.h"
#include "battery_low.h"
#include "power_off.h"
#endif

#if ALPHALOC_BATTERY_MONITOR || ALPHALOC_DISPLAY_I2C
#include "i2c_bus.h"
#endif

#ifdef ALPHALOC_NEOPIXEL_PIN
#include "neopixel.h"
#endif

#ifndef ALPHALOC_WIFI_WEB
#define ALPHALOC_WIFI_WEB 1
#endif

#if ALPHALOC_WIFI_WEB
#include "track.h"
#include "wifi_web.h"
#endif

#define GPS_UART_NUM UART_NUM_1
#ifndef GPS_UART_TX_PIN
#error "GPS_UART_TX_PIN must be set via build_flags"
#endif
#ifndef GPS_UART_RX_PIN
#error "GPS_UART_RX_PIN must be set via build_flags"
#endif
#ifndef GPS_UART_BAUD
#define GPS_UART_BAUD 9600
#endif

#ifndef ALPHALOC_FAKE_GPS
#define ALPHALOC_FAKE_GPS 0
#endif

#ifndef ALPHALOC_LIGHT_SLEEP
#define ALPHALOC_LIGHT_SLEEP 0
#endif

#ifndef ALPHALOC_VERBOSE
#define ALPHALOC_VERBOSE 0
#endif

static const char *TAG = "main";
static app_config_t s_cfg;
static atomic_bool s_config_window_active = false;
static atomic_bool s_pairing_rearm = false;
static bool s_nvs_ok;
#if ALPHALOC_DISPLAY
static _Atomic TaskHandle_t s_display_task; // NULL while there is no display.
#endif

static bool get_location_for_send(gps_fix_t *out_fix) {
  gps_fix_t fix;
  if (gps_get_latest(&fix) && fix.valid) {
    *out_fix = fix;
    return true;
  }
  return false;
}

// Without a lock, the last position is sent until it is too old.
static void send_latest_location(void *ctx) {
  const app_config_t *cfg = (const app_config_t *)ctx;
  app_config_t cfg_snapshot;
  if (!config_get_snapshot(cfg, &cfg_snapshot)) {
    cfg_snapshot = *cfg;
    config_validate(&cfg_snapshot);
  }
  gps_fix_t fix;
  if (get_location_for_send(&fix) &&
      gps_fix_usable(&fix, esp_timer_get_time(), cfg_snapshot.max_gps_age_s)) {
    ble_client_send_location(&fix);
  }
}

#if ALPHALOC_VERBOSE
// Shows whether the stack sizes are right: the least that was ever free.
static void log_free_stacks(void) {
  static const char *const names[] = {
      "nimble_host", "sys_evt",    "gps_task", "location_pub", "config_window",
      "battery",     "status_led", "display",  "httpd",        "wifi",
      "esp_timer",   "buttons",    "track",
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
    TaskHandle_t task = xTaskGetHandle(names[i]);
    if (task != NULL) {
      ESP_LOGI(TAG, "Free stack: %s %u", names[i],
               (unsigned)uxTaskGetStackHighWaterMark(task));
    }
  }
}
#endif

static void location_publisher_task(void *arg) {
  const app_config_t *cfg = (const app_config_t *)arg;
#if ALPHALOC_VERBOSE
  int64_t next_log_us = 0;
#endif
  while (true) {
#if ALPHALOC_VERBOSE
    if (esp_timer_get_time() >= next_log_us) {
      log_free_stacks();
      next_log_us = esp_timer_get_time() + 60000000LL;
    }
#endif
    send_latest_location(arg);
    app_config_t cfg_snapshot;
    if (!config_get_snapshot(cfg, &cfg_snapshot)) {
      cfg_snapshot = *cfg;
      config_validate(&cfg_snapshot);
    }
    vTaskDelay(pdMS_TO_TICKS(cfg_snapshot.gps_interval_ms));
  }
}

static void config_window_task(void *arg) {
  app_config_t *cfg = (app_config_t *)arg;
  app_config_t cfg_snapshot;
  if (!config_get_snapshot(cfg, &cfg_snapshot)) {
    cfg_snapshot = *cfg;
    config_validate(&cfg_snapshot);
  }
  TickType_t wake = xTaskGetTickCount();
  ble_client_set_pairing_window(true);
#if ALPHALOC_WIFI_WEB
  wifi_web_start(cfg);
#endif
  xTaskDelayUntil(&wake, pdMS_TO_TICKS(cfg_snapshot.config_window_s * 1000ULL));
  // Ignore presses during the initial window. Web activity never extends pairing.
  atomic_store(&s_pairing_rearm, false);
  ble_client_set_pairing_window(false);
#if ALPHALOC_WIFI_WEB
  // Keep WiFi available for the page or a new pairing window, up to one hour.
  uint32_t pairing_left_s = 0;
  for (uint32_t s = cfg_snapshot.config_window_s; s < CONFIG_WINDOW_MAX_S; ++s) {
    if (atomic_exchange(&s_pairing_rearm, false)) {
      ble_client_set_pairing_window(true);
      pairing_left_s = cfg_snapshot.config_window_s;
    } else if (pairing_left_s == 0 && !wifi_web_in_use()) {
      break;
    }
    xTaskDelayUntil(&wake, pdMS_TO_TICKS(1000));
    if (pairing_left_s > 0 && --pairing_left_s == 0) {
      ble_client_set_pairing_window(false);
    }
  }
  ble_client_set_pairing_window(false);
  wifi_web_stop();
#endif
  atomic_store(&s_config_window_active, false);
  vTaskDelete(NULL);
}

static void open_config_window(void) {
  // Without NVS, settings cannot be saved and WiFi cannot start.
  if (!s_nvs_ok) {
    return;
  }
  if (atomic_exchange(&s_config_window_active, true)) {
    atomic_store(&s_pairing_rearm, true);
    return;
  }
  if (xTaskCreate(config_window_task, "config_window", 4096, &s_cfg, 5, NULL) !=
      pdPASS) {
    ESP_LOGE(TAG, "Failed to create config_window_task");
    atomic_store(&s_config_window_active, false);
  }
}

static void on_button(button_event_t event) {
  if (event == BUTTON_LONG) {
    open_config_window();
  }
#if ALPHALOC_DISPLAY
  TaskHandle_t display = atomic_load(&s_display_task);
  if (display != NULL) {
    xTaskNotifyGive(display);
  }
#endif
}

#if ALPHALOC_BATTERY_MONITOR
static void battery_task(void *arg) {
  (void)arg;
  uint8_t low_readings = 0;
  battery_read_now();
  // Without a battery, the voltage can look like one just after power-on.
  vTaskDelay(pdMS_TO_TICKS(10000));
  while (true) {
    battery_status_t status = {0};
    battery_read_now();
    battery_get_status(&status);
    if (battery_low_confirmed(&status, &low_readings)) {
      power_off_request();
    }
    vTaskDelay(pdMS_TO_TICKS(low_readings > 0 ? 10000 : 60000));
  }
}

// After a brown-out, or when woken after switching off, one low reading is
// enough. Starting WiFi could drain the battery further or cause a restart loop.
// After any other start, battery_task() decides.
static bool battery_empty_at_start(void) {
  esp_reset_reason_t reason = esp_reset_reason();
  battery_status_t status;
  return (reason == ESP_RST_BROWNOUT || reason == ESP_RST_DEEPSLEEP) &&
         battery_read_now() && battery_get_status(&status) &&
         battery_is_low(&status);
}
#endif

#ifdef ALPHALOC_NEOPIXEL_PIN
// Green if the camera receives locations, cyan if it accepts them but none was
// sent recently, yellow if bonded but not accepting them, blue if connected
// only, red if not connected.
static void set_camera_led(ble_camera_status_t status) {
  switch (status) {
  case BLE_CAMERA_OK:
    neopixel_set_rgb(0, 255, 0);
    break;
  case BLE_CAMERA_IDLE:
    neopixel_set_rgb(0, 255, 255);
    break;
  case BLE_CAMERA_WAIT:
    neopixel_set_rgb(255, 180, 0);
    break;
  case BLE_CAMERA_PAIR:
    neopixel_set_rgb(0, 0, 255);
    break;
  default:
    neopixel_set_rgb(255, 0, 0);
    break;
  }
}

static void status_led_task(void *arg) {
  const app_config_t *cfg = (const app_config_t *)arg;
  const uint8_t brightness = 8;
  const TickType_t on_ms = pdMS_TO_TICKS(150);
  const TickType_t off_ms = pdMS_TO_TICKS(150);
  const TickType_t cycle_ms = pdMS_TO_TICKS(5000);

  neopixel_init(ALPHALOC_NEOPIXEL_PIN, brightness);

  while (true) {
    TickType_t cycle_start = xTaskGetTickCount();

    app_config_t cfg_snapshot;
    if (!config_get_snapshot(cfg, &cfg_snapshot)) {
      cfg_snapshot = *cfg;
      config_validate(&cfg_snapshot);
    }

    // One flash for each camera that can be connected.
    for (unsigned i = 0; i < cfg_snapshot.max_cameras; ++i) {
      set_camera_led(ble_client_camera_status(i));
      vTaskDelay(on_ms);
      neopixel_set_rgb(0, 0, 0);
      vTaskDelay(off_ms);
    }

    // GPS status: green if currently locked, yellow if the fix is weak or the
    // last position is still sent without a lock, red otherwise. Fake GPS
    // shows violet.
    gps_status_t gps_status;
    bool gps_ok = gps_get_status(&gps_status) && gps_status.has_lock;
    bool gps_held = false;
    if (!gps_ok) {
      gps_fix_t fix;
      gps_held = get_location_for_send(&fix) &&
                 gps_fix_usable(&fix, esp_timer_get_time(),
                                cfg_snapshot.max_gps_age_s);
    }
    if (gps_ok) {
#if ALPHALOC_FAKE_GPS
      neopixel_set_rgb(128, 0, 255);
#else
      if (gps_status.weak_fix) {
        neopixel_set_rgb(255, 180, 0);
      } else {
        neopixel_set_rgb(0, 255, 0);
      }
#endif
    } else if (gps_held) {
      neopixel_set_rgb(255, 180, 0);
    } else {
      neopixel_set_rgb(255, 0, 0);
    }
    vTaskDelay(on_ms);
    neopixel_set_rgb(0, 0, 0);
    vTaskDelay(off_ms);

    // Battery status: green >50%, yellow >30%, red otherwise (if enabled).
#if ALPHALOC_BATTERY_MONITOR
    battery_status_t bat = {0};
    if (battery_get_status(&bat) && bat.valid) {
      if (bat.percent > 50.0f) {
        neopixel_set_rgb(0, 255, 0);
      } else if (bat.percent > 30.0f) {
        neopixel_set_rgb(255, 180, 0);
      } else {
        neopixel_set_rgb(255, 0, 0);
      }
      vTaskDelay(on_ms);
      neopixel_set_rgb(0, 0, 0);
      vTaskDelay(off_ms);
    }
#endif

    // Wi-Fi status: blue if web server/AP active.
#if ALPHALOC_WIFI_WEB
    if (atomic_load(&s_config_window_active)) {
      neopixel_set_rgb(0, 0, 255);
      vTaskDelay(on_ms);
      neopixel_set_rgb(0, 0, 0);
      vTaskDelay(off_ms);
    }
#endif

    TickType_t elapsed = xTaskGetTickCount() - cycle_start;
    if (elapsed < cycle_ms) {
      vTaskDelay(cycle_ms - elapsed);
    }
  }
}
#endif

#if ALPHALOC_DISPLAY
static display_camera_t display_camera(unsigned camera) {
  switch (ble_client_camera_status(camera)) {
  case BLE_CAMERA_OK:
    return DISPLAY_CAMERA_OK;
  case BLE_CAMERA_IDLE:
    return DISPLAY_CAMERA_IDLE;
  case BLE_CAMERA_WAIT:
    return DISPLAY_CAMERA_WAIT;
  case BLE_CAMERA_PAIR:
    return DISPLAY_CAMERA_PAIR;
  default:
    return DISPLAY_CAMERA_OFF;
  }
}

static void fill_display_status(const app_config_t *cfg,
                                display_status_t *status) {
  memset(status, 0, sizeof(*status));
  app_config_t cfg_snapshot;
  if (!config_get_snapshot(cfg, &cfg_snapshot)) {
    cfg_snapshot = *cfg;
    config_validate(&cfg_snapshot);
  }

  status->camera = display_camera(0);
  status->two_cameras = cfg_snapshot.max_cameras > 1;
  if (status->two_cameras) {
    status->camera_2 = display_camera(1);
  }
  status->alternate = (esp_timer_get_time() / 5000000) % 2 != 0;

  gps_status_t gps_status;
  bool gps_lock = false;
  if (gps_get_status(&gps_status)) {
    status->satellites = gps_status.satellites;
    status->visible = gps_status.visible;
    status->strong = gps_status.strong;
    gps_lock = gps_status.has_lock;
    if (gps_status.has_lock) {
#if ALPHALOC_FAKE_GPS
      status->gps = DISPLAY_GPS_FAKE;
#else
      status->gps = gps_status.weak_fix ? DISPLAY_GPS_WEAK : DISPLAY_GPS_OK;
#endif
    }
  }

  gps_fix_t fix;
  if (get_location_for_send(&fix)) {
    int64_t now = esp_timer_get_time();
    int64_t age_us = now - fix.last_fix_time_us;
    status->position_known = true;
    status->position_expired =
        !gps_fix_usable(&fix, now, cfg_snapshot.max_gps_age_s);
    status->position_age_s = age_us > 0 ? (uint32_t)(age_us / 1000000LL) : 0;
    if (!gps_lock && !status->position_expired) {
      status->gps = DISPLAY_GPS_HOLD; // The last position is still sent.
    }
  }

#if ALPHALOC_BATTERY_MONITOR
  battery_status_t bat = {0};
  if (battery_get_status(&bat) && bat.valid) {
    status->battery_known = true;
    status->battery_percent = (uint8_t)bat.percent;
  }
  status->usb_power = bat.usb_power;
#endif

#if ALPHALOC_WIFI_WEB
  status->wifi_on = atomic_load(&s_config_window_active);
  wifi_web_get_address(status->wifi_address, sizeof(status->wifi_address));
  if (wifi_web_password_needed(&cfg_snapshot) &&
      config_ap_pass_is_generated(&cfg_snapshot)) {
    strncpy(status->hotspot_pass, cfg_snapshot.ap_pass,
            sizeof(status->hotspot_pass) - 1);
  }
#endif
}

static void display_task(void *arg) {
  const app_config_t *cfg = (const app_config_t *)arg;
  if (!display_init()) {
    vTaskDelete(NULL);
    return;
  }
  // The logo blinks for two seconds. Nothing waits for it.
  for (int i = 1; i < 4; ++i) {
    vTaskDelay(pdMS_TO_TICKS(500));
    display_show_boot(i % 2 == 0);
  }
  vTaskDelay(pdMS_TO_TICKS(500));
  atomic_store(&s_display_task, xTaskGetCurrentTaskHandle());
  while (true) {
    display_status_t status;
    fill_display_status(cfg, &status);
    app_config_t cfg_snapshot;
    if (!config_get_snapshot(cfg, &cfg_snapshot)) {
      cfg_snapshot = *cfg;
      config_validate(&cfg_snapshot);
    }
    display_show_status(&status, cfg_snapshot.display_off_s);
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) > 0) {
      display_wake(); // A button was pressed.
    }
  }
}
#endif

// Keep the config window closed after unattended restarts. Starting WiFi
// after a brown-out could also cause another brown-out.
static bool started_by_user(esp_reset_reason_t reason) {
  switch (reason) {
  case ESP_RST_POWERON:   // Power applied or RESET pressed.
  case ESP_RST_EXT:
  case ESP_RST_SW:        // Restart from the web interface.
  case ESP_RST_DEEPSLEEP: // BOOT pressed after low-battery shutdown.
  case ESP_RST_USB:
  case ESP_RST_JTAG:
    return true;
  default:
    return false;
  }
}

#define START_RETRY_MAGIC 0x57A27000u
#define START_RETRIES_MAX 3
static RTC_NOINIT_ATTR struct {
  uint32_t magic;
  uint32_t retries;
  esp_reset_reason_t reason;
} s_start_retry;

// Preserve the original reset reason so retrying a fault reset cannot open
// WiFi or pairing. After the last retry, keep the working services available.
static esp_reset_reason_t check_start(bool ok) {
  esp_reset_reason_t reason = esp_reset_reason();
  uint32_t retries = 0;
  if (reason == ESP_RST_SW && s_start_retry.magic == START_RETRY_MAGIC) {
    reason = s_start_retry.reason;
    retries = s_start_retry.retries;
  }
  s_start_retry.magic = 0;
  if (ok) {
    return reason;
  }
  if (retries >= START_RETRIES_MAX) {
    ESP_LOGE(TAG, "Startup still failing after %u retries", (unsigned)retries);
    return reason;
  }
  ESP_LOGE(TAG, "Startup failed, restarting");
  vTaskDelay(pdMS_TO_TICKS(1000));
  s_start_retry.reason = reason;
  s_start_retry.retries = retries + 1;
  s_start_retry.magic = START_RETRY_MAGIC;
  esp_restart();
}

void app_main(void) {
  ESP_LOGI(TAG, "AlphaLoc starting");

  gps_config_t gps_cfg = {
      .uart_num = GPS_UART_NUM,
      .tx_pin = GPS_UART_TX_PIN,
      .rx_pin = GPS_UART_RX_PIN,
      .baud_rate = GPS_UART_BAUD,
      .on_lock = send_latest_location,
      .on_lock_ctx = &s_cfg,
  };
#if ALPHALOC_BATTERY_MONITOR || ALPHALOC_DISPLAY_I2C
  esp_err_t bus_err = i2c_bus_init();
  if (bus_err != ESP_OK) {
    ESP_LOGE(TAG, "I2C bus init failed: %s", esp_err_to_name(bus_err));
  }
#endif
#if ALPHALOC_BATTERY_MONITOR
  battery_init();
  if (power_off_requested() || battery_empty_at_start()) {
    power_off(&gps_cfg);
  }
#endif

#if CONFIG_PM_ENABLE
  // Configure automatic light sleep (Issue 3.4)
  esp_pm_config_t pm_config = {
      .max_freq_mhz = 160,
      .min_freq_mhz = 40,
      .light_sleep_enable =
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE && ALPHALOC_LIGHT_SLEEP
          true,
#else
          false,
#endif
  };
  esp_err_t pm_err = esp_pm_configure(&pm_config);
  if (pm_err == ESP_OK) {
    ESP_LOGI(TAG, "Power management: light sleep %s",
             pm_config.light_sleep_enable ? "enabled" : "disabled");
  } else {
    ESP_LOGW(TAG, "Power management configuration failed: %s",
             esp_err_to_name(pm_err));
  }
#if !ALPHALOC_LIGHT_SLEEP
  ESP_LOGI(TAG, "Automatic light sleep disabled for BLE camera reliability");
#elif !CONFIG_FREERTOS_USE_TICKLESS_IDLE
  ESP_LOGW(TAG, "Automatic light sleep disabled - enable "
                "CONFIG_FREERTOS_USE_TICKLESS_IDLE");
#endif
#else
  ESP_LOGW(TAG, "Power management disabled in sdkconfig - enable "
                "CONFIG_PM_ENABLE for light sleep");
#endif

#ifdef ALPHALOC_STEMMA_QT_DISABLE_PIN
  // Disable STEMMA QT power for lower power usage when unused.
  gpio_config_t stemma_cfg = {
      .pin_bit_mask = 1ULL << ALPHALOC_STEMMA_QT_DISABLE_PIN,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  esp_err_t stemma_err = gpio_config(&stemma_cfg);
  if (stemma_err == ESP_OK) {
    stemma_err = gpio_set_level(ALPHALOC_STEMMA_QT_DISABLE_PIN, 0);
  }
  if (stemma_err != ESP_OK) {
    ESP_LOGW(TAG, "STEMMA QT power stays on: %s", esp_err_to_name(stemma_err));
  }
#endif
  esp_err_t err = nvs_flash_init();
  s_nvs_ok = err == ESP_OK;
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
#ifdef ALPHALOC_FACTORY_RESET
    if (ALPHALOC_FACTORY_RESET) {
      err = nvs_flash_erase();
      if (err == ESP_OK) {
        err = nvs_flash_init();
      }
      s_nvs_ok = err == ESP_OK;
      if (!s_nvs_ok) {
        ESP_LOGE(TAG, "Factory reset failed: %s", esp_err_to_name(err));
      }
    } else {
      ESP_LOGW(TAG, "NVS needs erase but factory reset disabled; keeping data");
    }
#else
    ESP_LOGW(TAG,
             "NVS needs erase but factory reset flag not set; keeping data");
#endif
  } else if (err != ESP_OK) {
    ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
  }

  config_load(&s_cfg);
  config_validate(&s_cfg);

  bool gps_started = gps_init(&gps_cfg);
  bool ble_started = ble_client_init(&s_cfg);
  ble_client_set_focus_callback(send_latest_location, &s_cfg);

  BaseType_t ret;
#if ALPHALOC_BATTERY_MONITOR
  // power_off_request() also stops WiFi on this stack.
  ret = xTaskCreate(battery_task, "battery", 4096, NULL, 4, NULL);
  if (ret != pdPASS) {
    ESP_LOGE(TAG, "Failed to create battery_task");
  }
#endif
  ret = xTaskCreate(location_publisher_task, "location_pub", 4096, &s_cfg, 5,
                    NULL);
  if (ret != pdPASS) {
    ESP_LOGE(TAG, "Failed to create location_publisher_task");
  }
  esp_reset_reason_t reason =
      check_start(gps_started && ble_started && ret == pdPASS);

#if ALPHALOC_WIFI_WEB
  track_init(&s_cfg);
#endif
  // Without NVS, GPS uses the defaults and camera pairings last only until
  // power-off. The next boot can allow first pairing again.
  if (!s_nvs_ok) {
    ESP_LOGE(TAG, "NVS unavailable: settings use defaults, no config window");
  }
  if (started_by_user(reason)) {
    open_config_window();
  }
  buttons_init(on_button);
#ifdef ALPHALOC_NEOPIXEL_PIN
  ret = xTaskCreate(status_led_task, "status_led", 3072, &s_cfg, 1, NULL);
  if (ret != pdPASS) {
    ESP_LOGE(TAG, "Failed to create status_led_task");
  }
#endif
#if ALPHALOC_DISPLAY
  ret = xTaskCreate(display_task, "display", 4096, &s_cfg, 1, NULL);
  if (ret != pdPASS) {
    ESP_LOGE(TAG, "Failed to create display_task");
  }
#endif
  ESP_LOGI(TAG, "AlphaLoc started");
}
