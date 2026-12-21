// Runs on the development machine, from the project root:
//   cc -Wall -Iinclude src/button_press.c test/host/test_button_press.c \
//     -o /tmp/button_test
//   /tmp/button_test

#include <stdio.h>

#include "button_press.h"

static int s_failures;
static int64_t s_now_us;
static button_press_t s_button;

// Holds one state for a while and checks the events in it.
static void check(const char *name, bool down, int ms, int want_short,
                  int want_long) {
  int shorts = 0;
  int longs = 0;
  for (int t = 0; t < ms; t += 10) {
    button_event_t event = button_press_update(&s_button, down, s_now_us);
    shorts += event == BUTTON_SHORT;
    longs += event == BUTTON_LONG;
    s_now_us += 10000;
  }
  if (shorts != want_short || longs != want_long) {
    printf("FAIL %s: %d short, %d long, want %d, %d\n", name, shorts, longs,
           want_short, want_long);
    s_failures++;
  }
}

int main(void) {
  check("held from before the start", true, 5000, 0, 0);
  check("released after the start", false, 100, 0, 0);

  check("pressed", true, 100, 0, 0);
  check("short press", false, 100, 1, 0);
  check("almost long", true, 2990, 0, 0);
  check("still a short press", false, 100, 1, 0);

  check("long press, once", true, 10000, 0, 1);
  check("released after a long press", false, 100, 0, 0);
  check("pressed again", true, 100, 0, 0);
  check("short again", false, 100, 1, 0);

  check("bounce", true, 10, 0, 0);
  check("bounce is no press", false, 100, 0, 0);

  printf(s_failures ? "%d FAILED\n" : "OK\n", s_failures);
  return s_failures != 0;
}
