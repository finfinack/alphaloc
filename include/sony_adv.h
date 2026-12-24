#ifndef ALPHALOC_SONY_ADV_H
#define ALPHALOC_SONY_ADV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// True if the manufacturer data starts with Sony's company ID and camera type.
bool sony_adv_is_camera(const uint8_t *data, size_t len);

// True if the manufacturer data of a Sony camera, starting at the company ID,
// says that its pairing menu is not open. False if it does not say.
bool sony_adv_pairing_closed(const uint8_t *data, size_t len);

#endif
