#ifndef ALPHALOC_WIFI_WEB_H
#define ALPHALOC_WIFI_WEB_H

#include <stdbool.h>
#include <stddef.h>

#include "config.h"

void wifi_web_start(app_config_t *cfg);
void wifi_web_stop(void);
// True while a browser shows the page, which asks for the status all the time.
bool wifi_web_in_use(void);
bool wifi_web_hotspot_active(void);
// Writes the IP address of the page, or "" while there is none.
void wifi_web_get_address(char *out, size_t out_len);

#endif
