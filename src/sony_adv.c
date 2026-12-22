#include "sony_adv.h"

// Company ID, device type, protocol version and model code, 2 bytes each. Then
// tags of 3 bytes: an ID and a little-endian value.
#define TAGS_OFFSET 8
#define TAG_LEN 3
#define TAG_FEATURES 0x22
#define FEATURE_PAIRING_OPEN 0x40

bool sony_adv_pairing_closed(const uint8_t *data, size_t len) {
  for (size_t i = TAGS_OFFSET; i + TAG_LEN <= len; i += TAG_LEN) {
    if (data[i] == TAG_FEATURES) {
      return (data[i + 1] & FEATURE_PAIRING_OPEN) == 0;
    }
  }
  return false;
}
