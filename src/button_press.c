#include "button_press.h"

// Shorter contacts are not a press.
#define PRESS_MIN_US 20000LL
#define LONG_PRESS_US 3000000LL

button_event_t button_press_update(button_press_t *button, bool down,
                                   int64_t now_us) {
  if (!button->ready) {
    // A press that began before the start does not count, such as the one that
    // woke AlphaLoc.
    button->ready = !down;
    return BUTTON_NONE;
  }
  if (down && !button->down) {
    button->down = true;
    button->reported = false;
    button->down_since_us = now_us;
    return BUTTON_NONE;
  }
  if (!button->down) {
    return BUTTON_NONE;
  }
  int64_t held_us = now_us - button->down_since_us;
  if (down) {
    if (!button->reported && held_us >= LONG_PRESS_US) {
      button->reported = true;
      return BUTTON_LONG;
    }
    return BUTTON_NONE;
  }
  button->down = false;
  return !button->reported && held_us >= PRESS_MIN_US ? BUTTON_SHORT
                                                      : BUTTON_NONE;
}
