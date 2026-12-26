// Runs on the development machine, from the project root:
//   test/host/run.sh

#include <stdio.h>

#include "prefix_list.h"

static int s_failures;

static void check(const char *value, const char *list, bool want) {
  if (prefix_list_match(value, list) != want) {
    printf("FAIL \"%s\" in \"%s\": want %d\n", value, list, want);
    s_failures++;
  }
}

int main(void) {
  check("ILCE-7M4", "", true);
  check("", "", true);
  check("ILCE-7M4", "ILCE-7", true);
  check("ILCE-7M4", "ilce-7", true);
  check("ILCE-7M4", "ILCE-7M4K", false);
  check("ILCE-7M4", "ZV-E1", false);
  check("", "ILCE", false);

  check("ILCE-7M4", "ILCE-7,ZV-E1", true);
  check("ZV-E1", "ILCE-7,ZV-E1", true);
  check("ZV-E1", "ILCE-7 , ZV-E1 ", true);
  check("DSC-RX1", "ILCE-7,ZV-E1", false);
  check("My camera", "ILCE, My cam", true); // Spaces inside count.
  check("DD:EE:FF:01:02:03", "AA:BB:CC,DD:EE", true);
  check("AA:BB:CD:01:02:03", "AA:BB:CC,DD:EE", false);

  // Empty entries must not match everything.
  check("ZV-E1", "ILCE-7,", false);
  check("ZV-E1", ",ILCE-7", false);
  check("ZV-E1", "ILCE-7, ,", false);
  check("ILCE-7M4", ",,ILCE-7", true);
  check("ILCE-7M4", ",", false);
  check("ILCE-7M4", " ", false);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
