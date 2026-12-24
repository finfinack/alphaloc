// Stands in for ESP-IDF in the host tests.
#pragma once

// A function, so that a value that is only logged still counts as used.
static inline void host_log(const char *tag, const char *format, ...) {
  (void)tag;
  (void)format;
}

#define ESP_LOGE(tag, ...) host_log(tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) host_log(tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) host_log(tag, __VA_ARGS__)
#define ESP_LOG_BUFFER_HEX(tag, buffer, len) ((void)(tag))
