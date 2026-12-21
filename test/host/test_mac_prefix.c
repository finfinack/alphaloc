// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/mac_prefix.c test/host/test_mac_prefix.c \
//     -o /tmp/mac_test && /tmp/mac_test

#include <stdio.h>
#include <string.h>

#include "mac_prefix.h"

static int s_failures;

// want is NULL if the input is not valid.
static void check(const char *input, const char *want) {
  char prefix[MAC_PREFIX_LEN];
  strcpy(prefix, input);
  bool ok = mac_prefix_normalize(prefix);
  if (ok != (want != NULL) || strcmp(prefix, want ? want : input) != 0) {
    printf("FAIL \"%s\": %s, \"%s\"\n", input, ok ? "valid" : "invalid",
           prefix);
    s_failures++;
  }
}

int main(void) {
  check("", "");
  check("AA:BB:CC", "AA:BB:CC");
  check("AABBCC", "AA:BB:CC");
  check("aa-bb-cc", "AA:BB:CC");
  check("aa bb", "AA:BB");
  check("AA:BB:", "AA:BB");
  check("a", "A");
  check("aabbc", "AA:BB:C");
  check("AA:BB:CC:DD:EE:FF", "AA:BB:CC:DD:EE:FF");
  check("aabbccddeeff", "AA:BB:CC:DD:EE:FF");
  check("aabbccddeeff0", NULL);
  check("A:BB", NULL);
  check("AA:GG", NULL);
  check("Sony", NULL);
  check(":", NULL);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
