#ifndef ALPHALOC_GPS_H
#define ALPHALOC_GPS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
  double lat_deg;
  double lon_deg;
  bool valid; // A saved position exists; check last_fix_time_us before sending.
  bool time_valid; // The time and the date are known.
  uint16_t year;
  uint8_t month;
  uint8_t day;
  uint8_t hour;
  uint8_t minute;
  uint8_t second;
  int64_t last_fix_time_us;
} gps_fix_t;

typedef enum {
  GPS_CONSTELLATION_NONE = 0,
  GPS_CONSTELLATION_GPS = 1 << 0,
  GPS_CONSTELLATION_GLONASS = 1 << 1,
  GPS_CONSTELLATION_GALILEO = 1 << 2,
  GPS_CONSTELLATION_BEIDOU = 1 << 3,
} gps_constellation_t;

typedef struct {
  bool has_lock;
  bool weak_fix; // With has_lock: the position may be far off.
  uint8_t satellites; // In use.
  gps_constellation_t constellations;
  // The search: satellites in the sky, and those received well enough.
  uint8_t visible;
  uint8_t strong;
  bool no_data; // No sentence with a valid checksum for over five seconds.
} gps_status_t;

typedef struct {
  int uart_num;
  int tx_pin;
  int rx_pin;
  int baud_rate;
  // Called on a new lock and when a fresh position replaces a stale one,
  // so the camera need not wait for the next regular update. May be NULL.
  void (*on_lock)(void *ctx);
  void *on_lock_ctx;
} gps_config_t;

// False if the GPS task or its UART could not be initialized.
bool gps_init(const gps_config_t *cfg);
// Puts a MediaTek receiver (Adafruit Ultimate GPS) into standby. Other receivers
// ignore this and keep running. Call instead of gps_init(), before deep sleep;
// gps_init() wakes the receiver again.
void gps_standby(const gps_config_t *cfg);
bool gps_get_latest(gps_fix_t *out_fix);
bool gps_get_status(gps_status_t *out_status);
// Advance the fix's UTC date/time by elapsed seconds, e.g. when resending a
// retained position. No-op without a valid date/time.
void gps_fix_advance_time(gps_fix_t *fix, uint32_t seconds);
// True if the fix has a position that may still be sent: at most max_age_s old
// at now_us. Without a lock, this is the last position, held.
bool gps_fix_usable(const gps_fix_t *fix, int64_t now_us, uint32_t max_age_s);

#endif
