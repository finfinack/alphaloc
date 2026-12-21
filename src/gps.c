#include "gps.h"

#include <ctype.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gps_parse.h"

#define GPS_UART_BUF_SIZE 2048
// Small, so that a sentence is parsed soon after it arrived.
#define GPS_READ_SIZE 256

static const char *TAG = "gps";

#ifndef ALPHALOC_FAKE_GPS
#define ALPHALOC_FAKE_GPS 0
#endif

#define FAKE_LAT_DEG 48.137154
#define FAKE_LON_DEG 11.576124
#define FAKE_YEAR 2024
#define FAKE_MONTH 1
#define FAKE_DAY 1
#define FAKE_HOUR 12
#define FAKE_MINUTE 0
#define FAKE_SECOND 0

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
  bool locked = gps_state_feed(&s_state, line, esp_timer_get_time());
  xSemaphoreGive(s_fix_mutex);
  if (locked) {
    VLOGI("GPS lock");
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

static void gps_task(void *arg) {
  uint8_t rx_buf[GPS_READ_SIZE];
  char line_buf[GPS_LINE_MAX];
  size_t line_len = 0;

  while (true) {
    int len = read_available(rx_buf, sizeof(rx_buf));

    // Add error handling for UART read failures
    if (len < 0) {
      ESP_LOGE(TAG, "UART read error: %d", len);
      vTaskDelay(pdMS_TO_TICKS(100));
      line_len = 0; // Reset buffer on error
      continue;
    }

    if (len == 0) {
      continue;
    }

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

void gps_init(const gps_config_t *cfg) {
  if (!cfg) {
    ESP_LOGE(TAG, "GPS config is null");
    return;
  }
  s_cfg = *cfg;
  s_fix_mutex = xSemaphoreCreateMutex();
  if (s_fix_mutex == NULL) {
    ESP_LOGE(TAG, "Failed to create GPS mutex");
    return;
  }
  gps_state_init(&s_state);

#if ALPHALOC_FAKE_GPS
  if (xSemaphoreTake(s_fix_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
    s_state.fix = (gps_fix_t){
        .lat_deg = FAKE_LAT_DEG,
        .lon_deg = FAKE_LON_DEG,
        .valid = true,
        .time_valid = true,
        .year = FAKE_YEAR,
        .month = FAKE_MONTH,
        .day = FAKE_DAY,
        .hour = FAKE_HOUR,
        .minute = FAKE_MINUTE,
        .second = FAKE_SECOND,
    };
    s_state.status = (gps_status_t){
        .has_lock = true,
        .satellites = 8,
        .constellations = GPS_CONSTELLATION_GPS,
    };
    xSemaphoreGive(s_fix_mutex);
  }
  ESP_LOGI(TAG, "Fake GPS enabled");
  return;
#endif

  uart_config_t uart_cfg = {
      .baud_rate = s_cfg.baud_rate,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      // The default clock can change with CPU frequency scaling, which would
      // change the baud rate. The crystal does not.
      .source_clk = UART_SCLK_XTAL,
  };

  ESP_ERROR_CHECK(
      uart_driver_install(s_cfg.uart_num, GPS_UART_BUF_SIZE, 0, 0, NULL, 0));
  ESP_ERROR_CHECK(uart_param_config(s_cfg.uart_num, &uart_cfg));
  ESP_ERROR_CHECK(uart_set_pin(s_cfg.uart_num, s_cfg.tx_pin, s_cfg.rx_pin,
                               UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

  // Bump stack to avoid overflow when parsing/logging NMEA sentences.
  BaseType_t ret = xTaskCreate(gps_task, "gps_task", 6144, NULL, 5, NULL);
  if (ret != pdPASS) {
    ESP_LOGE(TAG, "Failed to create GPS task");
    return;
  }
  ESP_LOGI(TAG, "GPS task started");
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
  // Simulate a continuously available fix without changing its test date/time.
  out_fix->last_fix_time_us = esp_timer_get_time();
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
