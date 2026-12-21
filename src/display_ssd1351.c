// Waveshare 1.5inch RGB OLED Module: 128x128, SSD1351, 4-wire SPI.

#include "display.h"

#if ALPHALOC_DISPLAY_SSD1351

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if !defined(ALPHALOC_DISPLAY_MOSI_PIN) || !defined(ALPHALOC_DISPLAY_SCK_PIN) || \
    !defined(ALPHALOC_DISPLAY_CS_PIN) || !defined(ALPHALOC_DISPLAY_DC_PIN) ||    \
    !defined(ALPHALOC_DISPLAY_RST_PIN)
#error "ALPHALOC_DISPLAY_{MOSI,SCK,CS,DC,RST}_PIN must be set via build_flags"
#endif

// Quarter turns, 0 to 3.
#ifndef ALPHALOC_DISPLAY_ROTATION
#define ALPHALOC_DISPLAY_ROTATION 0
#endif
// Scan directions, with 64K colours and the panel's colour order.
#if ALPHALOC_DISPLAY_ROTATION == 0
#define REMAP 0x74
#elif ALPHALOC_DISPLAY_ROTATION == 1
#define REMAP 0x77
#elif ALPHALOC_DISPLAY_ROTATION == 2
#define REMAP 0x66
#elif ALPHALOC_DISPLAY_ROTATION == 3
#define REMAP 0x65
#else
#error "ALPHALOC_DISPLAY_ROTATION must be 0 to 3"
#endif

#define SPI_HOST_ID SPI2_HOST
#define SPI_CLOCK_HZ (8 * 1000 * 1000)
#define ROWS_PER_TRANSFER 8

#define BRIGHTNESS_BRIGHT 0x0F
#define BRIGHTNESS_DIM 0x03

typedef struct {
  uint8_t cmd;
  uint8_t len;
  uint8_t params[3];
} panel_cmd_t;

static const char *TAG = "ssd1351";
static esp_lcd_panel_io_handle_t s_io;
static DMA_ATTR uint8_t s_rows[ROWS_PER_TRANSFER * DISPLAY_WIDTH * 2];

static bool send(int cmd, const void *params, size_t len) {
  esp_err_t err = esp_lcd_panel_io_tx_param(s_io, cmd, params, len);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "SPI transfer failed: %s", esp_err_to_name(err));
  }
  return err == ESP_OK;
}

// Does nothing if an earlier attempt already set up the bus.
static bool connect_panel(void) {
  if (s_io != NULL) {
    return true;
  }
  spi_bus_config_t bus_cfg = {
      .mosi_io_num = ALPHALOC_DISPLAY_MOSI_PIN,
      .miso_io_num = -1,
      .sclk_io_num = ALPHALOC_DISPLAY_SCK_PIN,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
      .max_transfer_sz = sizeof(s_rows),
  };
  esp_err_t err = spi_bus_initialize(SPI_HOST_ID, &bus_cfg, SPI_DMA_CH_AUTO);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "SPI setup failed: %s", esp_err_to_name(err));
    return false;
  }
  esp_lcd_panel_io_spi_config_t io_cfg = {
      .cs_gpio_num = ALPHALOC_DISPLAY_CS_PIN,
      .dc_gpio_num = ALPHALOC_DISPLAY_DC_PIN,
      .spi_mode = 0,
      .pclk_hz = SPI_CLOCK_HZ,
      .trans_queue_depth = 1,
      .lcd_cmd_bits = 8,
      .lcd_param_bits = 8,
  };
  err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI_HOST_ID, &io_cfg,
                                 &s_io);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "SPI device setup failed: %s", esp_err_to_name(err));
    s_io = NULL;
    spi_bus_free(SPI_HOST_ID);
    return false;
  }
  return true;
}

bool display_panel_init(void) {
  gpio_config_t rst_cfg = {
      .pin_bit_mask = 1ULL << ALPHALOC_DISPLAY_RST_PIN,
      .mode = GPIO_MODE_OUTPUT,
  };
  esp_err_t err = gpio_config(&rst_cfg);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Reset pin config failed: %s", esp_err_to_name(err));
    return false;
  }
  gpio_set_level(ALPHALOC_DISPLAY_RST_PIN, 0);
  vTaskDelay(pdMS_TO_TICKS(10) + 1);
  gpio_set_level(ALPHALOC_DISPLAY_RST_PIN, 1);
  vTaskDelay(pdMS_TO_TICKS(10) + 1);

  if (!connect_panel()) {
    return false;
  }

  static const panel_cmd_t init[] = {
      {0xFD, 1, {0x12}},             // Unlock
      {0xFD, 1, {0xB1}},             // Unlock the remaining commands
      {0xAE, 0, {0}},                // Display off
      {0xB3, 1, {0xF1}},             // Clock
      {0xCA, 1, {127}},              // 128 rows
      {0xA2, 1, {0x00}},             // No row offset
      {0xA1, 1, {0x00}},             // Start at row 0
      {0xA0, 1, {REMAP}},            // Scan directions and colour format
      {0xB5, 1, {0x00}},             // GPIO off
      {0xAB, 1, {0x01}},             // Internal regulator
      {0xB1, 1, {0x32}},             // Pre-charge
      {0xBE, 1, {0x05}},             // Deselect level
      {0xA6, 0, {0}},                // Not inverted
      {0xC1, 3, {0xC8, 0x80, 0xC8}}, // Contrast per colour
      {0xC7, 1, {BRIGHTNESS_BRIGHT}},
      {0xB4, 3, {0xA0, 0xB5, 0x55}}, // Segment low voltage
      {0xB6, 1, {0x01}},             // Second pre-charge
  };
  for (size_t i = 0; i < sizeof(init) / sizeof(init[0]); ++i) {
    if (!send(init[i].cmd, init[i].params, init[i].len)) {
      return false;
    }
  }
  return true;
}

bool display_panel_draw(const uint8_t frame[DISPLAY_FRAME_SIZE],
                        const uint16_t palette[16]) {
  static const uint8_t full[] = {0, 127};
  if (!send(0x15, full, sizeof(full)) || !send(0x75, full, sizeof(full)) ||
      !send(0x5C, NULL, 0)) {
    return false;
  }
  const uint8_t *in = frame;
  for (int row = 0; row < DISPLAY_HEIGHT; row += ROWS_PER_TRANSFER) {
    uint8_t *out = s_rows;
    while (out < s_rows + sizeof(s_rows)) {
      const uint16_t left = palette[*in >> 4];
      const uint16_t right = palette[*in & 0x0F];
      ++in;
      *out++ = (uint8_t)(left >> 8);
      *out++ = (uint8_t)left;
      *out++ = (uint8_t)(right >> 8);
      *out++ = (uint8_t)right;
    }
    if (!send(-1, s_rows, sizeof(s_rows))) {
      return false;
    }
  }
  return true;
}

bool display_panel_set_on(bool on) { return send(on ? 0xAF : 0xAE, NULL, 0); }

bool display_panel_set_dim(bool dim) {
  const uint8_t brightness = dim ? BRIGHTNESS_DIM : BRIGHTNESS_BRIGHT;
  return send(0xC7, &brightness, 1);
}

#endif
