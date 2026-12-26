#include "prefix_list.h"

#include <string.h>
#include <strings.h>

bool prefix_list_match(const char *value, const char *list) {
  if (list[0] == '\0') {
    return true;
  }
  for (;;) {
    list += strspn(list, " ");
    size_t end = strcspn(list, ",");
    size_t len = end;
    while (len > 0 && list[len - 1] == ' ') {
      len--;
    }
    // An empty entry, such as after a trailing comma, must not match all.
    if (len > 0 && strncasecmp(value, list, len) == 0) {
      return true;
    }
    if (list[end] == '\0') {
      return false;
    }
    list += end + 1;
  }
}
