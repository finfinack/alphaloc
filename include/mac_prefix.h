#ifndef ALPHALOC_MAC_PREFIX_H
#define ALPHALOC_MAC_PREFIX_H

#include <stdbool.h>

#define MAC_PREFIX_LEN 18 // "AA:BB:CC:DD:EE:FF" and the terminating zero.

// Rewrites the start of a MAC address as "AA:BB:C". The digits may be separated
// by ':', '-', spaces or nothing. Leaves it unchanged and returns false if it is
// not the start of a MAC address. Empty is valid.
bool mac_prefix_normalize(char prefix[MAC_PREFIX_LEN]);

#endif
