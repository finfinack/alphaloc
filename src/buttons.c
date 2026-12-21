#include "buttons.h"

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef ALPHALOC_BUTTON_PIN

// Longer than contacts bounce, shorter than a press.
#define POLL_MS 40

static const char *TAG = "buttons";

static const gpio_num_t k_pins[] = {
    ALPHALOC_BUTTON_PIN,
#ifdef ALPHALOC_BUTTON_2_PIN
    ALPHALOC_BUTTON_2_PIN,
#endif
};
#define BUTTON_COUNT (sizeof(k_pins) / sizeof(k_pins[0]))

static void (*s_on_press)(button_event_t event);

static void button_task(void *arg) {
  (void)arg;
  button_press_t buttons[BUTTON_COUNT] = {0};
  while (true) {
    for (size_t i = 0; i < BUTTON_COUNT; ++i) {
      button_event_t event = button_press_update(
          &buttons[i], gpio_get_level(k_pins[i]) == 0, esp_timer_get_time());
      if (event != BUTTON_NONE) {
        s_on_press(event);
      }
    }
    vTaskDelay(pdMS_TO_TICKS(POLL_MS));
  }
}

void buttons_init(void (*on_press)(button_event_t event)) {
  s_on_press = on_press;
  gpio_config_t cfg = {
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_ENABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  for (size_t i = 0; i < BUTTON_COUNT; ++i) {
    cfg.pin_bit_mask |= 1ULL << k_pins[i];
  }
  esp_err_t err = gpio_config(&cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Button setup failed: %s", esp_err_to_name(err));
    return;
  }
  if (xTaskCreate(button_task, "buttons", 3072, NULL, 3, NULL) != pdPASS) {
    ESP_LOGE(TAG, "Failed to create button task");
  }
}

#else

void buttons_init(void (*on_press)(button_event_t event)) { (void)on_press; }

#endif
