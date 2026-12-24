// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/sony_adv.c test/host/test_sony_adv.c \
//     -o /tmp/adv_test && /tmp/adv_test

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sony_adv.h"

static int s_failures;

static void check(const char *name, const uint8_t *data, size_t len,
                  bool want) {
  // An exact copy, so that the memory checks catch reads past the end.
  uint8_t *copy = malloc(len ? len : 1);
  if (copy == NULL) {
    abort();
  }
  memcpy(copy, data, len);
  if (sony_adv_pairing_closed(copy, len) != want) {
    printf("FAIL %s: want %d\n", name, want);
    s_failures++;
  }
  free(copy);
}

static void check_camera(const char *name, const uint8_t *data, size_t len,
                         bool want) {
  if (sony_adv_is_camera(data, len) != want) {
    printf("FAIL camera %s: want %d\n", name, want);
    s_failures++;
  }
}

#define HEADER 0x2D, 0x01, 0x03, 0x00, 0x64, 0x00, 0x45, 0x31

int main(void) {
  const uint8_t open[] = {HEADER, 0x22, 0xEF, 0x00, 0x21, 0x40, 0x00};
  const uint8_t closed[] = {HEADER, 0x22, 0xAF, 0x00, 0x21, 0x40, 0x00};
  const uint8_t second[] = {HEADER, 0x21, 0x40, 0x00, 0x22, 0xAF, 0x00};
  // 0x22 as the value of another tag.
  const uint8_t value[] = {HEADER, 0x21, 0x22, 0x00, 0x22, 0xEF, 0x00};
  const uint8_t no_tag[] = {HEADER, 0x21, 0x40, 0x00};

  const uint8_t camera[] = {0x2D, 0x01, 0x03, 0x00};
  const uint8_t swapped[] = {0x2D, 0x01, 0x00, 0x03};
  const uint8_t other_company[] = {0x2D, 0x00, 0x03, 0x00};
  const uint8_t other_type[] = {0x2D, 0x01, 0x01, 0x00};
  const uint8_t truncated[] = {0x2D, 0x01, 0x03};
  check_camera("full advert", open, sizeof(open), true);
  check_camera("prefix only", camera, sizeof(camera), true);
  check_camera("swapped type", swapped, sizeof(swapped), false);
  check_camera("other company", other_company, sizeof(other_company), false);
  check_camera("other type", other_type, sizeof(other_type), false);
  check_camera("truncated", truncated, sizeof(truncated), false);
  check_camera("absent", NULL, 0, false);

  check("open", open, sizeof(open), false);
  check("closed", closed, sizeof(closed), true);
  check("second tag", second, sizeof(second), true);
  check("value of another tag", value, sizeof(value), false);
  check("no tag", no_tag, sizeof(no_tag), false);
  check("tag cut off", closed, 10, false);
  check("header only", closed, 8, false);
  check("header cut off", closed, 4, false);
  check("empty", closed, 0, false);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
