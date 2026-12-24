// Stands in for ESP-IDF in the host tests, which keep the values in memory.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define ESP_ERR_NVS_NOT_FOUND 0x1102
#define ESP_ERR_NVS_TYPE_MISMATCH 0x1103
#define ESP_ERR_NVS_INVALID_LENGTH 0x110c

typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out);
void nvs_close(nvs_handle_t nvs);
esp_err_t nvs_commit(nvs_handle_t nvs);
esp_err_t nvs_get_u8(nvs_handle_t nvs, const char *key, uint8_t *out);
esp_err_t nvs_get_u16(nvs_handle_t nvs, const char *key, uint16_t *out);
esp_err_t nvs_get_i16(nvs_handle_t nvs, const char *key, int16_t *out);
esp_err_t nvs_get_u32(nvs_handle_t nvs, const char *key, uint32_t *out);
// *len is the size of out, and the length with the terminating zero afterwards.
esp_err_t nvs_get_str(nvs_handle_t nvs, const char *key, char *out,
                      size_t *len);
esp_err_t nvs_set_u8(nvs_handle_t nvs, const char *key, uint8_t value);
esp_err_t nvs_set_i16(nvs_handle_t nvs, const char *key, int16_t value);
esp_err_t nvs_set_u32(nvs_handle_t nvs, const char *key, uint32_t value);
esp_err_t nvs_set_str(nvs_handle_t nvs, const char *key, const char *value);
