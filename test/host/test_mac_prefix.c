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

static void check_list(const char *input, const char *want) {
  char list[MAC_PREFIX_LIST_LEN];
  strcpy(list, input);
  bool ok = mac_prefix_list_normalize(list);
  if (ok != (want != NULL) || strcmp(list, want ? want : input) != 0) {
    printf("FAIL list \"%s\": %s, \"%s\"\n", input, ok ? "valid" : "invalid",
           list);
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

  check_list("", "");
  check_list("aabbcc", "AA:BB:CC");
  check_list("aabbcc, dd-ee", "AA:BB:CC,DD:EE");
  check_list(" AA:BB , ,CC:DD,", "AA:BB,CC:DD");
  check_list("AA:BB:CC:DD:EE:01,AA:BB:CC:DD:EE:02,AA:BB:CC:DD:EE:03",
             "AA:BB:CC:DD:EE:01,AA:BB:CC:DD:EE:02,AA:BB:CC:DD:EE:03");
  check_list("AA:BB,Sony", NULL);
  check_list("AA:BB:CC:DD:EE:FF:00", NULL);
  check_list(",", NULL);
  check_list(" ", NULL);
  // Four addresses fit without separators, but not with them.
  check_list("aabbccddee01,aabbccddee02,aabbccddee03,aabbccddee04", NULL);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
