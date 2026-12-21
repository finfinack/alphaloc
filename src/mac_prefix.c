#include "mac_prefix.h"

#include <ctype.h>
#include <string.h>

bool mac_prefix_normalize(char prefix[MAC_PREFIX_LEN]) {
  char out[MAC_PREFIX_LEN];
  size_t len = 0;
  int digits = 0;
  for (const char *p = prefix; *p != '\0'; ++p) {
    if (*p == ':' || *p == '-' || *p == ' ') {
      // Only between bytes: "A:BB" is more likely a typo than "AB:B".
      if (digits % 2 != 0) {
        return false;
      }
      continue;
    }
    if (!isxdigit((unsigned char)*p) || digits == 12) {
      return false;
    }
    if (digits > 0 && digits % 2 == 0) {
      out[len++] = ':';
    }
    out[len++] = (char)toupper((unsigned char)*p);
    digits++;
  }
  // Only separators.
  if (digits == 0 && prefix[0] != '\0') {
    return false;
  }
  out[len] = '\0';
  memcpy(prefix, out, len + 1);
  return true;
}
