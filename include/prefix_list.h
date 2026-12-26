#ifndef ALPHALOC_PREFIX_LIST_H
#define ALPHALOC_PREFIX_LIST_H

#include <stdbool.h>

// True if value starts with one of the comma-separated prefixes. Ignores case,
// spaces around a prefix and empty entries. An empty list matches everything,
// one with only commas and spaces nothing.
bool prefix_list_match(const char *value, const char *list);

#endif
