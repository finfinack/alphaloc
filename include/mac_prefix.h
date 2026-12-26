#ifndef ALPHALOC_MAC_PREFIX_H
#define ALPHALOC_MAC_PREFIX_H

#include <stdbool.h>

#define MAC_PREFIX_LEN 18 // "AA:BB:CC:DD:EE:FF" and the terminating zero.

// Rewrites the start of a MAC address as "AA:BB:C". The digits may be separated
// by ':', '-', spaces or nothing. Leaves it unchanged and returns false if it is
// not the start of a MAC address. Empty is valid.
bool mac_prefix_normalize(char prefix[MAC_PREFIX_LEN]);

#define MAC_PREFIX_LIST_LEN 64 // Three full addresses.

// Rewrites a comma-separated list the same way, without spaces and empty
// entries. Leaves it unchanged and returns false if an entry is not valid, there
// are only commas, or the result is too long. Empty is valid.
bool mac_prefix_list_normalize(char list[MAC_PREFIX_LIST_LEN]);

#endif
