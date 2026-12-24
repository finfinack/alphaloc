#include "track.h"

#include <math.h>
#include <stdatomic.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gps.h"
#include "gps_parse.h"

#ifndef ALPHALOC_FAKE_GPS
#define ALPHALOC_FAKE_GPS 0
#endif

// See partitions.csv.
#define PARTITION_SUBTYPE 0x40
#define PARTITION_NAME "track"

#define INTERVAL_MS 10000
// Older positions are held ones, see gps_fix_usable().
#define LIVE_MAX_AGE_S 5
#define EXPIRE_INTERVAL_S 3600u
// Points dated later than this have a wrong date.
#define FUTURE_MAX_S 86400u

static const char *TAG = "track";

static const esp_partition_t *s_partition;
static track_flash_t s_flash;
static track_log_t s_log; // Protected by s_mutex.
static SemaphoreHandle_t s_mutex;
static atomic_bool s_available;
static atomic_bool s_has_points;

static bool flash_ok(const char *action, esp_err_t err) {
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "Flash %s failed: %s", action, esp_err_to_name(err));
  }
  return err == ESP_OK;
}

static bool flash_read(uint32_t offset, void *data, size_t len) {
  return flash_ok("read", esp_partition_read(s_partition, offset, data, len));
}

static bool flash_write(uint32_t offset, const void *data, size_t len) {
  return flash_ok("write", esp_partition_write(s_partition, offset, data, len));
}

static bool flash_erase(uint32_t offset, size_t len) {
  esp_err_t err = esp_partition_erase_range(s_partition, offset, len);
  vTaskDelay(1); // Erasing many sectors must not keep other tasks waiting.
  return flash_ok("erase", err);
}

// Call with s_mutex held.
static void update_has_points(void) {
  track_cursor_t cursor = {0};
  track_point_t points[16];
  // After a read failure there may be some.
  atomic_store(&s_has_points,
               track_log_read(&s_log, &cursor, points,
                              sizeof(points) / sizeof(points[0])) != 0);
}

static uint32_t build_time(void) {
  gps_fix_t fix = {0};
  return gps_parse_build_time(&fix, __DATE__, __TIME__)
             ? gps_fix_unix_time(&fix)
             : 0;
}

static bool expire(uint32_t now, uint32_t days, uint32_t built) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  bool ok = track_log_clock_plausible(&s_log, now, built);
  if (ok) {
    ok = track_log_expire(&s_log, now - days * 86400u, now + FUTURE_MAX_S);
    update_has_points();
  }
  xSemaphoreGive(s_mutex);
  return ok;
}

static bool append(const track_point_t *point) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  bool ok = track_log_append(&s_log, *point);
  if (ok) {
    atomic_store(&s_has_points, true);
  }
  xSemaphoreGive(s_mutex);
  return ok;
}

// Returns false without a current position and time.
static bool get_live_point(track_point_t *point, uint32_t *uptime) {
  gps_status_t status;
  gps_fix_t fix;
  if (!gps_get_status(&status) || !status.has_lock || !gps_get_latest(&fix) ||
      !gps_fix_usable(&fix, esp_timer_get_time(), LIVE_MAX_AGE_S)) {
    return false;
  }
  *uptime = (uint32_t)(fix.last_fix_time_us / 1000000);
  *point = (track_point_t){
      .time = gps_fix_unix_time(&fix),
      .lat_e7 = (int32_t)lround(fix.lat_deg * 1e7),
      .lon_e7 = (int32_t)lround(fix.lon_deg * 1e7),
      .satellites = status.satellites,
  };
  return point->time != 0;
}

static void track_task(void *arg) {
  const app_config_t *shared_cfg = (const app_config_t *)arg;
  track_clock_t clock = {0};
  track_point_t last = {0};
  uint32_t expired_at = 0;
  uint32_t expired_days = 0;
  const uint32_t built = build_time();
  bool ready = false;
  bool warned = false;
  while (true) {
    track_point_t point;
    uint32_t point_uptime;
    bool live = get_live_point(&point, &point_uptime);
    if (live) {
      track_clock_update(&clock, point.time, point_uptime);
    }
    uint32_t now = track_clock_now(
        &clock, (uint32_t)(esp_timer_get_time() / 1000000));
    app_config_t cfg;
    if (now == 0) {
      ready = false; // Recheck after a clock jump, even within the same hour.
    } else if (config_get_snapshot(shared_cfg, &cfg)) {
      if (!ready || cfg.track_days != expired_days ||
          now - expired_at >= EXPIRE_INTERVAL_S) {
        ready = expire(now, cfg.track_days, built);
        if (ready) {
          expired_at = now;
          expired_days = cfg.track_days;
        } else if (!warned) {
          ESP_LOGW(TAG, "Track recording paused: implausible time or flash error");
        }
        warned = !ready;
      }
      // A bad timestamp written now would make the next clock check pass.
      if (ready && cfg.track_log && live && track_point_due(&last, &point) &&
          append(&point)) {
        last = point;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(INTERVAL_MS));
  }
}

void track_init(const app_config_t *cfg) {
  s_partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                         PARTITION_SUBTYPE, PARTITION_NAME);
  if (s_partition == NULL) {
    ESP_LOGW(TAG, "No track partition: flash the partition table");
    return;
  }
  s_mutex = xSemaphoreCreateMutex();
  s_flash = (track_flash_t){.size = s_partition->size,
                            .read = flash_read,
                            .write = flash_write,
                            .erase = flash_erase};
  if (s_mutex == NULL || !track_log_open(&s_log, &s_flash)) {
    ESP_LOGE(TAG, "Track log not available");
    return;
  }
  update_has_points();
  // Fake GPS must never drive expiry or recording. Keep download and manual
  // deletion available without starting the background task.
  if (!ALPHALOC_FAKE_GPS &&
      xTaskCreate(track_task, "track", 4096, (void *)cfg, 2, NULL) != pdPASS) {
    ESP_LOGE(TAG, "Failed to create track task");
    return;
  }
  atomic_store(&s_available, true);
}

bool track_available(void) { return atomic_load(&s_available); }

bool track_has_points(void) { return atomic_load(&s_has_points); }

int track_read(track_cursor_t *cursor, track_point_t *out, int max) {
  if (!track_available()) {
    return -1;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  int count = track_log_read(&s_log, cursor, out, max);
  xSemaphoreGive(s_mutex);
  return count;
}

bool track_clear(void) {
  if (!track_available()) {
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  bool ok = track_log_clear(&s_log);
  update_has_points();
  xSemaphoreGive(s_mutex);
  return ok;
}
