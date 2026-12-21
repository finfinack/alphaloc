#ifndef ALPHALOC_BUTTON_PRESS_H
#define ALPHALOC_BUTTON_PRESS_H

// Tells short from long presses. No ESP-IDF calls, so that it can be tested on
// the development machine, see test/host/test_button_press.c.

#include <stdbool.h>
#include <stdint.h>

typedef enum {
  BUTTON_NONE = 0,
  BUTTON_SHORT, // Reported on release.
  BUTTON_LONG,  // Reported while still held.
} button_event_t;

typedef struct {
  bool ready;
  bool down;
  bool reported;
  int64_t down_since_us;
} button_press_t; // Start with all zeros.

// Call often while the button is down, and at every change.
button_event_t button_press_update(button_press_t *button, bool down,
                                   int64_t now_us);

#endif
