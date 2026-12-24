#include "gps.h"

#include <ctype.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gps_parse.h"

#define GPS_UART_BUF_SIZE 2048
// Small, so that a sentence is parsed soon after it arrived.
#define GPS_READ_SIZE 256
#define GPS_WAKE_INTERVAL_S 10

static const char *TAG = "gps";

#ifndef ALPHALOC_FAKE_GPS
#define ALPHALOC_FAKE_GPS 0
#endif

#define FAKE_LAT_DEG 48.137154
#define FAKE_LON_DEG 11.576124

#ifndef ALPHALOC_VERBOSE
#define ALPHALOC_VERBOSE 0
#endif

#ifndef ALPHALOC_LOG_NMEA
#define ALPHALOC_LOG_NMEA 0
#endif

#if ALPHALOC_VERBOSE
#define VLOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
#else
#define VLOGI(...) ((void)0)
#endif

#if ALPHALOC_LOG_NMEA
#define NMEALOGI(...) ESP_LOGI(TAG, __VA_ARGS__)
#else
#define NMEALOGI(...) ((void)0)
#endif

static gps_state_t s_state; // Protected by s_fix_mutex.
static SemaphoreHandle_t s_fix_mutex;
static gps_config_t s_cfg;

static void handle_line(const char *line) {
  NMEALOGI("NMEA: %s", line);
  if (xSemaphoreTake(s_fix_mutex, pdMS_TO_TICKS(50)) != pdTRUE) {
    return;
  }
  bool notify = gps_state_feed(&s_state, line, esp_timer_get_time());
  xSemaphoreGive(s_fix_mutex);
  if (notify) {
    VLOGI("GPS lock or fresh position");
    if (s_cfg.on_lock) {
      s_cfg.on_lock(s_cfg.on_lock_ctx);
    }
  }
}

// Waits for data and returns what has arrived. uart_read_bytes() with a larger
// size would wait for a pause in the data, which a busy receiver hardly makes.
static int read_available(uint8_t *buf, size_t size) {
  int len = uart_read_bytes(s_cfg.uart_num, buf, 1, pdMS_TO_TICKS(1000));
  if (len <= 0) {
    return len;
  }
  size_t available = 0;
  if (uart_get_buffered_data_len(s_cfg.uart_num, &available) != ESP_OK) {
    return len;
  }
  if (available > size - 1) {
    available = size - 1;
  }
  if (available > 0) {
    int more = uart_read_bytes(s_cfg.uart_num, buf + 1, available, 0);
    if (more > 0) {
      len += more;
    }
  }
  return len;
}

// An empty line wakes a receiver left in standby.
static void wake_receiver(void) {
  int written = uart_write_bytes(s_cfg.uart_num, "\r\n", 2);
  if (written != 2) {
    ESP_LOGW(TAG, "GPS wake write failed: %d", written);
  }
}

static void gps_task(void *arg) {
  uint8_t rx_buf[GPS_READ_SIZE];
  char line_buf[GPS_LINE_MAX];
  size_t line_len = 0;
  int silent_s = 0;

  esp_err_t err = esp_task_wdt_add(NULL);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "GPS task is not watched: %s", esp_err_to_name(err));
  }

  while (true) {
    if (err == ESP_OK) {
      esp_task_wdt_reset();
    }
    int len = read_available(rx_buf, sizeof(rx_buf));

    // Add error handling for UART read failures
    if (len < 0) {
      ESP_LOGE(TAG, "UART read error: %d", len);
      vTaskDelay(pdMS_TO_TICKS(100));
      line_len = 0; // Reset buffer on error
      continue;
    }

    if (len == 0) {
      // Each empty read waited one second. Any received byte ends the silence.
      if (++silent_s >= GPS_WAKE_INTERVAL_S) {
        silent_s = 0;
        wake_receiver();
      }
      continue;
    }
    silent_s = 0;

#if ALPHALOC_LOG_NMEA
    ESP_LOG_BUFFER_CHAR(TAG, rx_buf, len);
#endif

    for (int i = 0; i < len; ++i) {
      char c = (char)rx_buf[i];
      if (c == '\n' || c == '\r') {
        if (line_len == 0) {
          continue;
        }
        line_buf[line_len] = '\0';
        handle_line(line_buf);
        line_len = 0;
        continue;
      }

      // A sentence starts at '$', also after bytes of an earlier one were lost.
      if (c == '$') {
        line_len = 0;
      }
      // Add bounds check to prevent buffer overflow
      if (isprint((unsigned char)c) && line_len < sizeof(line_buf) - 1) {
        line_buf[line_len++] = c;
      } else if (line_len >= sizeof(line_buf) - 1) {
        // Buffer full, discard this sentence
        line_len = 0;
      }
    }
  }
}

static esp_err_t start_uart(const gps_config_t *cfg) {
  uart_config_t uart_cfg = {
      .baud_rate = cfg->baud_rate,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      // The default clock can change with CPU frequency scaling, which would
      // change the baud rate. The crystal does not.
      .source_clk = UART_SCLK_XTAL,
  };
  esp_err_t err =
      uart_driver_install(cfg->uart_num, GPS_UART_BUF_SIZE, 0, 0, NULL, 0);
  if (err == ESP_OK) {
    err = uart_param_config(cfg->uart_num, &uart_cfg);
  }
  if (err == ESP_OK) {
    err = uart_set_pin(cfg->uart_num, cfg->tx_pin, cfg->rx_pin,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
  }
  if (err == ESP_OK) {
    err = gpio_hold_dis(cfg->tx_pin); // Held by gps_standby().
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "GPS UART setup failed: %s", esp_err_to_name(err));
  }
  return err;
}

void gps_standby(const gps_config_t *cfg) {
  if (start_uart(cfg) != ESP_OK) {
    return;
  }
  static const char standby[] = "$PMTK161,0*28\r\n";
  uart_write_bytes(cfg->uart_num, standby, sizeof(standby) - 1);
  esp_err_t err = uart_wait_tx_done(cfg->uart_num, pdMS_TO_TICKS(200));
  if (err == ESP_OK) {
    // Any signal on this line wakes the receiver, so keep it steady.
    err = gpio_hold_en(cfg->tx_pin);
  }
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "GPS standby failed: %s", esp_err_to_name(err));
  }
}

bool gps_init(const gps_config_t *cfg) {
  if (!cfg) {
    ESP_LOGE(TAG, "GPS config is null");
    return false;
  }
  s_cfg = *cfg;
  s_fix_mutex = xSemaphoreCreateMutex();
  if (s_fix_mutex == NULL) {
    ESP_LOGE(TAG, "Failed to create GPS mutex");
    return false;
  }
  gps_state_init(&s_state);

#if ALPHALOC_FAKE_GPS
  if (xSemaphoreTake(s_fix_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    s_state.fix = (gps_fix_t){
        .lat_deg = FAKE_LAT_DEG,
        .lon_deg = FAKE_LON_DEG,
        .valid = true,
    };
    // The real time is not known. The build time is the closest guess.
    if (!gps_parse_build_time(&s_state.fix, __DATE__, __TIME__)) {
      ESP_LOGE(TAG, "No fake time: build time not recognized");
    }
    s_state.status = (gps_status_t){
        .has_lock = true,
        .satellites = 8,
        .constellations = GPS_CONSTELLATION_GPS,
    };
    xSemaphoreGive(s_fix_mutex);
  }
  ESP_LOGI(TAG, "Fake GPS enabled");
  return true;
#endif

  // Without GPS, the settings page still works and shows that there is no fix.
  if (start_uart(&s_cfg) != ESP_OK) {
    return false;
  }
  wake_receiver();

  // Bump stack to avoid overflow when parsing/logging NMEA sentences.
  BaseType_t ret = xTaskCreate(gps_task, "gps_task", 6144, NULL, 5, NULL);
  if (ret != pdPASS) {
    ESP_LOGE(TAG, "Failed to create GPS task");
    return false;
  }
  ESP_LOGI(TAG, "GPS task started");
  return true;
}

bool gps_get_latest(gps_fix_t *out_fix) {
  if (!out_fix || !s_fix_mutex) {
    return false;
  }
  if (xSemaphoreTake(s_fix_mutex, pdMS_TO_TICKS(50)) != pdTRUE) {
    return false;
  }
  *out_fix = s_state.fix;
#if ALPHALOC_FAKE_GPS
  // A new fix every time, with a clock that runs.
  out_fix->last_fix_time_us = esp_timer_get_time();
  gps_fix_advance_time(out_fix,
                       (uint32_t)(out_fix->last_fix_time_us / 1000000));
#endif
  xSemaphoreGive(s_fix_mutex);
  return true;
}

bool gps_get_status(gps_status_t *out_status) {
  if (!out_status || !s_fix_mutex) {
    return false;
  }
  if (xSemaphoreTake(s_fix_mutex, pdMS_TO_TICKS(50)) != pdTRUE) {
    return false;
  }
#if ALPHALOC_FAKE_GPS
  *out_status = s_state.status;
#else
  gps_state_get_status(&s_state, esp_timer_get_time(), out_status);
#endif
  xSemaphoreGive(s_fix_mutex);
  return true;
}
