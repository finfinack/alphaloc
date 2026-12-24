#ifndef ALPHALOC_TRACK_LOG_H
#define ALPHALOC_TRACK_LOG_H

// The track log: positions in a ring of flash sectors, their expiry, and the GPX
// output. No ESP-IDF calls, so that it can be tested on the development machine,
// see test/host/test_track_log.c. track.c connects it to the device.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TRACK_SECTOR_SIZE 4096

// Like NOR flash: erasing sets whole sectors to 0xFF, writing only clears bits.
typedef struct {
  uint32_t size;
  bool (*read)(uint32_t offset, void *data, size_t len);
  bool (*write)(uint32_t offset, const void *data, size_t len);
  bool (*erase)(uint32_t offset, size_t len);
} track_flash_t;

typedef struct {
  uint32_t time; // UTC, seconds since 1970.
  int32_t lat_e7;
  int32_t lon_e7;
  uint8_t satellites;
  uint8_t reserved;
  uint16_t crc; // Set by track_log_append().
} track_point_t;

typedef struct {
  const track_flash_t *flash;
  uint32_t sectors;
  uint32_t head_seq; // Sectors are numbered in the order of use, 0 for none.
  uint32_t head_sector;
  uint32_t next_slot;
} track_log_t;

typedef struct {
  uint32_t seq;
  uint32_t slot;
} track_cursor_t; // Start with all zeros.

// Finds the points of earlier runs.
bool track_log_open(track_log_t *log, const track_flash_t *flash);
// Overwrites the oldest points when full.
bool track_log_append(track_log_t *log, track_point_t point);
// Reads up to max points, oldest first. Returns 0 at the end and -1 on failure.
int track_log_read(const track_log_t *log, track_cursor_t *cursor,
                   track_point_t *out, int max);
// Deletes the points outside this time range from the flash.
bool track_log_expire(track_log_t *log, uint32_t oldest, uint32_t newest);
bool track_log_clear(track_log_t *log);

// True if the point is far enough from the last one, in distance or time, to be
// worth storing. last->time is 0 if there is none.
bool track_point_due(const track_point_t *last, const track_point_t *point);

// Knows the time once GPS reported a steady one. A single wrong date must not
// delete the log.
typedef struct {
  bool started;
  int64_t offset; // UTC minus uptime, in seconds.
  uint32_t steady_since;
  bool trusted;
} track_clock_t; // Start with all zeros.
void track_clock_update(track_clock_t *clock, uint32_t gps_time,
                        uint32_t uptime);
// 0 while the time is not known.
uint32_t track_clock_now(const track_clock_t *clock, uint32_t uptime);
// Check a steady clock against the build time (0 if unknown) and saved points.
// On a read failure or an implausible date, skip both expiry and appends.
bool track_log_clock_plausible(const track_log_t *log, uint32_t now,
                               uint32_t built);

#define TRACK_GPX_START                                                        \
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"                               \
  "<gpx version=\"1.1\" creator=\"AlphaLoc\" "                                 \
  "xmlns=\"http://www.topografix.com/GPX/1/1\">\n"                             \
  "<trk><name>AlphaLoc</name><trkseg>\n"
#define TRACK_GPX_END "</trkseg></trk></gpx>\n"
#define TRACK_GPX_POINT_MAX 144
// Writes one point and returns its length. After a gap, a new segment starts.
// previous_time is 0 for the first point.
size_t track_gpx_point(char out[TRACK_GPX_POINT_MAX], const track_point_t *point,
                       uint32_t previous_time);

#endif
