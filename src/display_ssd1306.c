// One-colour I2C displays with an SSD1306, or an SSD1315, which takes the same
// commands:
// - Waveshare 0.49inch OLED Module, 64x32 (SSD1315)
// - Adafruit FeatherWing OLED, 128x32 (SSD1306)

#include "display.h"

#if ALPHALOC_DISPLAY_I2C

#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "i2c_bus.h"

#ifndef ALPHALOC_DISPLAY_I2C_ADDR
#define ALPHALOC_DISPLAY_I2C_ADDR 0x3C
#endif
#if ALPHALOC_DISPLAY_SSD1315
// The 64 columns of the panel are in the middle of the controller's 128.
#define DEFAULT_COLUMN_OFFSET 32
#define ROW_WIRING 0x12
#define PRECHARGE 0x22
#define DESELECT_LEVEL 0x00
#define CONTRAST_BRIGHT 0xCF
#else
#define DEFAULT_COLUMN_OFFSET 0
#define ROW_WIRING 0x02
#define PRECHARGE 0xF1
#define DESELECT_LEVEL 0x40
#define CONTRAST_BRIGHT 0x8F
#endif
#define CONTRAST_DIM 0x10

#ifndef ALPHALOC_DISPLAY_COLUMN_OFFSET
#define ALPHALOC_DISPLAY_COLUMN_OFFSET DEFAULT_COLUMN_OFFSET
#endif
// 0, or 2 for upside down.
#ifndef ALPHALOC_DISPLAY_ROTATION
#define ALPHALOC_DISPLAY_ROTATION 0
#endif
#if ALPHALOC_DISPLAY_ROTATION != 0 && ALPHALOC_DISPLAY_ROTATION != 2
#error "The one-colour displays support ALPHALOC_DISPLAY_ROTATION 0 and 2"
#endif

#define I2C_CLOCK_HZ 400000
#define I2C_TIMEOUT_MS 100

static const char *TAG = "ssd1306";
static esp_lcd_panel_io_handle_t s_io;

// Does nothing if an earlier attempt already added the device.
static bool connect_panel(void) {
  if (s_io != NULL) {
    return true;
  }
  i2c_master_bus_handle_t bus = i2c_bus_get();
  if (bus == NULL) {
    return false;
  }
  esp_lcd_panel_io_i2c_config_t io_cfg = {
      .dev_addr = ALPHALOC_DISPLAY_I2C_ADDR,
      .scl_speed_hz = I2C_CLOCK_HZ,
      .control_phase_bytes = 1,
      .dc_bit_offset = 6,
      .lcd_cmd_bits = 8,
      .lcd_param_bits = 8,
      .transaction_timeout_ms = I2C_TIMEOUT_MS,
  };
  esp_err_t err = esp_lcd_new_panel_io_i2c(bus, &io_cfg, &s_io);
  if (err != ESP_OK) {
    s_io = NULL;
    ESP_LOGW(TAG, "I2C setup failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

bool display_panel_init(void) {
  if (!connect_panel()) {
    return false;
  }

  static const uint8_t init[] = {
      0xAE,       // Display off
      0xD5, 0x80, // Clock
      0xA8, DISPLAY_HEIGHT - 1, // Rows
      0xD3, 0x00, // No row offset
      0x40,       // Start at row 0
      0x8D, 0x14, // Charge pump on
      0x20, 0x00, // Write row by row
#if ALPHALOC_DISPLAY_ROTATION == 0
      0xA1, 0xC8, // Column and row direction
#else
      0xA0, 0xC0,
#endif
      0xDA, ROW_WIRING,
      0x81, CONTRAST_BRIGHT,
      0xD9, PRECHARGE,
      0xDB, DESELECT_LEVEL,
      0x2E,       // No scrolling
      0xA4, 0xA6, // Show memory, not inverted
  };
  // The controller accepts the whole sequence as one command transfer.
  esp_err_t err =
      esp_lcd_panel_io_tx_param(s_io, init[0], init + 1, sizeof(init) - 1);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "No answer at address 0x%02x: %s", ALPHALOC_DISPLAY_I2C_ADDR,
             esp_err_to_name(err));
    // Keep s_io: deleting it aborts if the battery task is using the bus.
    return false;
  }
  return true;
}

bool display_panel_draw(const uint8_t frame[DISPLAY_FRAME_SIZE],
                        const uint16_t palette[16]) {
  (void)palette;
  const uint8_t columns[] = {
      ALPHALOC_DISPLAY_COLUMN_OFFSET,
      ALPHALOC_DISPLAY_COLUMN_OFFSET + DISPLAY_WIDTH - 1};
  const uint8_t pages[] = {0, DISPLAY_HEIGHT / 8 - 1};
  return esp_lcd_panel_io_tx_param(s_io, 0x21, columns, sizeof(columns)) ==
             ESP_OK &&
         esp_lcd_panel_io_tx_param(s_io, 0x22, pages, sizeof(pages)) ==
             ESP_OK &&
         esp_lcd_panel_io_tx_color(s_io, -1, frame, DISPLAY_FRAME_SIZE) ==
             ESP_OK;
}

bool display_panel_set_on(bool on) {
  return esp_lcd_panel_io_tx_param(s_io, on ? 0xAF : 0xAE, NULL, 0) == ESP_OK;
}

bool display_panel_set_dim(bool dim) {
  const uint8_t contrast = dim ? CONTRAST_DIM : CONTRAST_BRIGHT;
  return esp_lcd_panel_io_tx_param(s_io, 0x81, &contrast, 1) == ESP_OK;
}

#endif
