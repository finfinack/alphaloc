#include "web_form.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"

static bool url_decode(char *dst, const char *src, size_t src_len,
                        size_t dst_len) {
  if (dst_len == 0) {
    return false;
  }
  size_t di = 0;
  for (size_t si = 0; si < src_len; ++si) {
    if (di + 1 >= dst_len) {
      return false;
    }
    if (src[si] == '+') {
      dst[di++] = ' ';
    } else if (src[si] == '%') {
      if (src_len - si < 3 ||
          !isxdigit((unsigned char)src[si + 1]) ||
          !isxdigit((unsigned char)src[si + 2])) {
        return false;
      }
      char hex[3] = {src[si + 1], src[si + 2], '\0'};
      char decoded = (char)strtoul(hex, NULL, 16);
      if (decoded == '\0') {
        return false;
      }
      dst[di++] = decoded;
      si += 2;
    } else {
      dst[di++] = src[si];
    }
  }
  dst[di] = '\0';
  return true;
}

form_result_t form_get(const char *body, const char *key, char *out,
                       size_t out_len) {
  if (!out || out_len == 0) {
    return FORM_INVALID;
  }
  out[0] = '\0';
  if (!body || !key) {
    return FORM_INVALID;
  }
  const char *p = body;
  size_t key_len = strlen(key);
  while (*p) {
    const char *amp = strchr(p, '&');
    const char *end = amp ? amp : p + strlen(p);
    const char *eq = memchr(p, '=', (size_t)(end - p));
    size_t klen = (size_t)((eq ? eq : end) - p);
    if (klen == key_len && strncmp(p, key, key_len) == 0) {
      if (!eq) {
        return FORM_INVALID;
      }
      size_t vlen = (size_t)(end - eq - 1);
      if (!url_decode(out, eq + 1, vlen, out_len)) {
        out[0] = '\0';
        return FORM_INVALID;
      }
      return FORM_PRESENT;
    }
    if (!amp) {
      break;
    }
    p = amp + 1;
  }
  return FORM_MISSING;
}

bool form_get_password(const char *body, const char *key,
                       const char *clear_key, char *pass, size_t pass_len) {
  if (!pass || !pass_len) {
    return false;
  }
  char value[CONFIG_STR_MAX_64];
  char clear[4];
  size_t limit = pass_len < sizeof(value) ? pass_len : sizeof(value);
  form_result_t result = form_get(body, key, value, limit);
  form_result_t clear_result = form_get(body, clear_key, clear, sizeof(clear));
  if (result == FORM_INVALID || clear_result == FORM_INVALID) {
    return false;
  }
  if (clear_result == FORM_PRESENT) {
    if (value[0] != '\0') {
      return false;
    }
    pass[0] = '\0';
  } else if (value[0] != '\0') {
    strncpy(pass, value, pass_len - 1);
    pass[pass_len - 1] = '\0';
  }
  return true;
}
