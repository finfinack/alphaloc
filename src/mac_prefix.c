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

bool mac_prefix_list_normalize(char list[MAC_PREFIX_LIST_LEN]) {
  char out[MAC_PREFIX_LIST_LEN];
  size_t out_len = 0;
  const char *entry = list;
  for (;;) {
    entry += strspn(entry, " ");
    size_t end = strcspn(entry, ",");
    if (end > 0) {
      char prefix[MAC_PREFIX_LEN];
      if (end >= sizeof(prefix)) {
        return false;
      }
      memcpy(prefix, entry, end);
      prefix[end] = '\0';
      if (!mac_prefix_normalize(prefix)) {
        return false;
      }
      size_t len = strlen(prefix);
      size_t comma = out_len > 0 ? 1 : 0;
      if (out_len + comma + len >= sizeof(out)) {
        return false;
      }
      if (comma) {
        out[out_len++] = ',';
      }
      memcpy(out + out_len, prefix, len);
      out_len += len;
    }
    if (entry[end] == '\0') {
      break;
    }
    entry += end + 1;
  }
  if (out_len == 0 && list[0] != '\0') {
    return false;
  }
  out[out_len] = '\0';
  memcpy(list, out, out_len + 1);
  return true;
}
