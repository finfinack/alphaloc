#include "track_log.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// A sector starts with a header, which takes the place of one point.
#define SECTOR_MAGIC 0x31474C54u // "TLG1"
#define SLOT_SIZE 16u
#define SLOTS (TRACK_SECTOR_SIZE / SLOT_SIZE)
#define FIRST_SLOT 1u
#define BATCH 16

#define MIN_DISTANCE_M 15.0
#define MAX_PAUSE_S 300u
#define METERS_PER_E7_DEGREE 0.0111319

#define CLOCK_TOLERANCE_S 2
#define CLOCK_STEADY_S 30u
// The compiler reports local time, GPS reports UTC.
#define BUILD_TOLERANCE_S 86400u
// Allow long breaks between uses, but catch a 1024-week GPS rollover error.
#define MAX_UNUSED_S (5u * 365u * 86400u)

#define SEGMENT_GAP_S 900u

typedef struct {
  uint32_t magic;
  uint32_t seq;
  uint32_t seq_inverted;
  uint32_t reserved;
} sector_header_t;

_Static_assert(sizeof(track_point_t) == SLOT_SIZE, "one point per slot");
_Static_assert(sizeof(sector_header_t) == SLOT_SIZE, "one header per slot");
_Static_assert(SLOTS % BATCH == 0, "read whole batches within a sector");

static uint32_t slot_offset(uint32_t sector, uint32_t slot) {
  return sector * TRACK_SECTOR_SIZE + slot * SLOT_SIZE;
}

// CRC-16/CCITT. All bits set or cleared, as in free or deleted slots, is wrong.
static uint16_t point_crc(const track_point_t *point) {
  const uint8_t *data = (const uint8_t *)point;
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < offsetof(track_point_t, crc); ++i) {
    crc ^= (uint16_t)(data[i] << 8);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
  }
  return crc;
}

static bool point_valid(const track_point_t *point) {
  return point->time != 0 && point->time != UINT32_MAX &&
         point->crc == point_crc(point);
}

// Returns false on a read failure. *seq is 0 if the sector is not in use.
static bool read_seq(const track_log_t *log, uint32_t sector, uint32_t *seq) {
  sector_header_t header;
  if (!log->flash->read(slot_offset(sector, 0), &header, sizeof(header))) {
    return false;
  }
  bool valid = header.magic == SECTOR_MAGIC && header.seq == ~header.seq_inverted;
  *seq = valid ? header.seq : 0;
  return true;
}

// The ring goes round, so the sector follows from the number.
static uint32_t sector_of(const track_log_t *log, uint32_t seq) {
  uint32_t back = log->head_seq - seq;
  return (log->head_sector + log->sectors - back) % log->sectors;
}

static uint32_t first_seq(const track_log_t *log) {
  return log->head_seq > log->sectors ? log->head_seq - log->sectors + 1 : 1;
}

static bool blank(const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    if (data[i] != 0xFF) {
      return false;
    }
  }
  return true;
}

bool track_log_open(track_log_t *log, const track_flash_t *flash) {
  *log = (track_log_t){.flash = flash,
                       .sectors = flash->size / TRACK_SECTOR_SIZE};
  if (log->sectors < 2) {
    return false;
  }
  for (uint32_t sector = 0; sector < log->sectors; ++sector) {
    uint32_t seq;
    if (!read_seq(log, sector, &seq)) {
      return false;
    }
    if (seq > log->head_seq) {
      log->head_seq = seq;
      log->head_sector = sector;
    }
  }
  if (log->head_seq == 0) {
    return true;
  }
  // Continue after the last slot that is not free. It may be damaged, if the
  // power failed while it was written.
  for (uint32_t slot = SLOTS - 1; slot >= FIRST_SLOT; --slot) {
    uint8_t data[SLOT_SIZE];
    if (!flash->read(slot_offset(log->head_sector, slot), data, sizeof(data))) {
      return false;
    }
    if (!blank(data, sizeof(data))) {
      log->next_slot = slot + 1;
      return true;
    }
  }
  log->next_slot = FIRST_SLOT;
  return true;
}

static bool start_sector(track_log_t *log) {
  uint32_t sector =
      log->head_seq == 0 ? 0 : (log->head_sector + 1) % log->sectors;
  uint32_t seq = log->head_seq + 1;
  sector_header_t header = {.magic = SECTOR_MAGIC,
                            .seq = seq,
                            .seq_inverted = ~seq,
                            .reserved = UINT32_MAX};
  if (!log->flash->erase(slot_offset(sector, 0), TRACK_SECTOR_SIZE) ||
      !log->flash->write(slot_offset(sector, 0), &header, sizeof(header))) {
    return false;
  }
  log->head_seq = seq;
  log->head_sector = sector;
  log->next_slot = FIRST_SLOT;
  return true;
}

bool track_log_append(track_log_t *log, track_point_t point) {
  if ((log->head_seq == 0 || log->next_slot >= SLOTS) && !start_sector(log)) {
    return false;
  }
  point.reserved = 0;
  point.crc = point_crc(&point);
  // Never write a slot twice, also after a failure.
  uint32_t slot = log->next_slot++;
  return log->flash->write(slot_offset(log->head_sector, slot), &point,
                           sizeof(point));
}

int track_log_read(const track_log_t *log, track_cursor_t *cursor,
                   track_point_t *out, int max) {
  if (log->head_seq == 0) {
    return 0;
  }
  if (cursor->seq < first_seq(log)) {
    *cursor = (track_cursor_t){.seq = first_seq(log), .slot = FIRST_SLOT};
  }
  while (cursor->seq <= log->head_seq) {
    uint32_t sector = sector_of(log, cursor->seq);
    uint32_t seq;
    if (!read_seq(log, sector, &seq)) {
      return -1;
    }
    // The sector is free if all its points were deleted.
    if (cursor->slot >= SLOTS || seq != cursor->seq) {
      cursor->seq++;
      cursor->slot = FIRST_SLOT;
      continue;
    }
    uint32_t n = SLOTS - cursor->slot;
    if (n > (uint32_t)max) {
      n = (uint32_t)max;
    }
    if (!log->flash->read(slot_offset(sector, cursor->slot), out,
                          n * SLOT_SIZE)) {
      return -1;
    }
    cursor->slot += n;
    int found = 0;
    for (uint32_t i = 0; i < n; ++i) {
      if (point_valid(&out[i])) {
        out[found++] = out[i];
      }
    }
    if (found > 0) {
      return found;
    }
  }
  return 0;
}

// Counts the points to keep and the expired ones, and deletes the latter if
// asked to.
static bool scan_sector(const track_log_t *log, uint32_t sector,
                        uint32_t oldest, uint32_t newest, bool delete_expired,
                        uint32_t *kept, uint32_t *expired) {
  static const track_point_t deleted = {0};
  track_point_t points[BATCH];
  *kept = 0;
  *expired = 0;
  for (uint32_t slot = FIRST_SLOT; slot < SLOTS; ++slot) {
    uint32_t i = slot % BATCH;
    if (i == 0 || slot == FIRST_SLOT) {
      if (!log->flash->read(slot_offset(sector, slot - i), points,
                            sizeof(points))) {
        return false;
      }
    }
    if (!point_valid(&points[i])) {
      continue;
    }
    if (points[i].time >= oldest && points[i].time <= newest) {
      ++*kept;
      continue;
    }
    ++*expired;
    if (delete_expired && !log->flash->write(slot_offset(sector, slot),
                                             &deleted, sizeof(deleted))) {
      return false;
    }
  }
  return true;
}

bool track_log_expire(track_log_t *log, uint32_t oldest, uint32_t newest) {
  if (log->head_seq == 0) {
    return true;
  }
  for (uint32_t seq = first_seq(log); seq <= log->head_seq; ++seq) {
    uint32_t sector = sector_of(log, seq);
    uint32_t stored_seq;
    if (!read_seq(log, sector, &stored_seq)) {
      return false;
    }
    if (stored_seq != seq) {
      continue;
    }
    uint32_t kept;
    uint32_t expired;
    if (!scan_sector(log, sector, oldest, newest, false, &kept, &expired)) {
      return false;
    }
    // Keep the header of the current sector: it holds the number.
    if (kept == 0 && seq != log->head_seq) {
      if (!log->flash->erase(slot_offset(sector, 0), TRACK_SECTOR_SIZE)) {
        return false;
      }
    } else if (expired > 0 && !scan_sector(log, sector, oldest, newest, true,
                                           &kept, &expired)) {
      return false;
    }
  }
  return true;
}

// Skip a slow erase only if every byte is blank. A missing header
// or a failed read can hide positions that still need deleting.
static bool clear_sector(const track_log_t *log, uint32_t sector) {
  uint8_t data[BATCH * SLOT_SIZE];
  for (uint32_t slot = 0; slot < SLOTS; slot += BATCH) {
    bool read_ok =
        log->flash->read(slot_offset(sector, slot), data, sizeof(data));
    if (!read_ok || !blank(data, sizeof(data))) {
      bool erased = log->flash->erase(slot_offset(sector, 0), TRACK_SECTOR_SIZE);
      return erased && read_ok;
    }
  }
  return true;
}

bool track_log_clear(track_log_t *log) {
  bool ok = true;
  for (uint32_t sector = 0; sector < log->sectors; ++sector) {
    ok = clear_sector(log, sector) && ok;
  }
  // After a failure, some points may be left.
  return track_log_open(log, log->flash) && ok;
}

bool track_point_due(const track_point_t *last, const track_point_t *point) {
  if (last->time == 0 || point->time < last->time ||
      point->time - last->time >= MAX_PAUSE_S) {
    return true;
  }
  double north = ((double)point->lat_e7 - last->lat_e7) * METERS_PER_E7_DEGREE;
  double east = ((double)point->lon_e7 - last->lon_e7) * METERS_PER_E7_DEGREE *
                cos(point->lat_e7 / 1e7 * (3.14159265358979 / 180.0));
  return north * north + east * east >= MIN_DISTANCE_M * MIN_DISTANCE_M;
}

void track_clock_update(track_clock_t *clock, uint32_t gps_time,
                        uint32_t uptime) {
  int64_t offset = (int64_t)gps_time - uptime;
  if (!clock->started || llabs(offset - clock->offset) > CLOCK_TOLERANCE_S) {
    clock->started = true;
    clock->steady_since = uptime;
  }
  clock->offset = offset; // Follows the drift of the uptime.
  clock->trusted = uptime - clock->steady_since >= CLOCK_STEADY_S;
}

uint32_t track_clock_now(const track_clock_t *clock, uint32_t uptime) {
  return clock->trusted ? (uint32_t)(clock->offset + uptime) : 0;
}

bool track_log_clock_plausible(const track_log_t *log, uint32_t now,
                               uint32_t built) {
  if (now == 0 || (built > now && built - now > BUILD_TOLERANCE_S)) {
    return false;
  }
  track_cursor_t cursor = {0};
  track_point_t points[BATCH];
  uint32_t newest = 0;
  int count;
  while ((count = track_log_read(log, &cursor, points, BATCH)) > 0) {
    for (int i = 0; i < count; ++i) {
      if (points[i].time > newest) {
        newest = points[i].time;
      }
    }
  }
  // A plausible clock can still expire points incorrectly dated in the future.
  return count == 0 &&
         (newest == 0 || now < newest || now - newest <= MAX_UNUSED_S);
}

// printf() for coordinates without floating point rounding.
static int print_degrees(char *out, size_t len, const char *name,
                         int32_t value_e7) {
  uint32_t v = value_e7 < 0 ? 0u - (uint32_t)value_e7 : (uint32_t)value_e7;
  return snprintf(out, len, " %s=\"%s%" PRIu32 ".%07" PRIu32 "\"", name,
                  value_e7 < 0 ? "-" : "", v / 10000000u, v % 10000000u);
}

size_t track_gpx_point(char out[TRACK_GPX_POINT_MAX], const track_point_t *point,
                       uint32_t previous_time) {
  bool gap = previous_time != 0 && (point->time < previous_time ||
                                    point->time - previous_time > SEGMENT_GAP_S);
  char lat[24];
  char lon[24];
  print_degrees(lat, sizeof(lat), "lat", point->lat_e7);
  print_degrees(lon, sizeof(lon), "lon", point->lon_e7);
  time_t t = (time_t)point->time;
  struct tm utc;
  gmtime_r(&t, &utc);
  char time[24];
  strftime(time, sizeof(time), "%Y-%m-%dT%H:%M:%SZ", &utc);
  int n = snprintf(out, TRACK_GPX_POINT_MAX,
                   "%s<trkpt%s%s><time>%s</time><sat>%u</sat></trkpt>\n",
                   gap ? "</trkseg><trkseg>\n" : "", lat, lon, time,
                   (unsigned)point->satellites);
  return n > 0 && n < TRACK_GPX_POINT_MAX ? (size_t)n : 0;
}
