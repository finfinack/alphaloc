#ifndef ALPHALOC_BUTTONS_H
#define ALPHALOC_BUTTONS_H

#include "button_press.h"

// Watches the buttons on ALPHALOC_BUTTON_PIN and ALPHALOC_BUTTON_2_PIN, which
// connect to ground. Both do the same. on_press gets BUTTON_SHORT or BUTTON_LONG
// and runs in the button task. Does nothing without a pin.
void buttons_init(void (*on_press)(button_event_t event));

#endif
