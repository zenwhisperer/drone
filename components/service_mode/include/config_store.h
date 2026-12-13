#pragma once

#include <stdint.h>

#include "config_types.h"
#include "esp_err.h"

esp_err_t configStoreInit(void);
void configStoreDefaults(drone_config_t *out);
esp_err_t configStoreLoad(drone_config_t *out);
esp_err_t configStoreSave(const drone_config_t *in);

/* Returns 0/1, or -1 when no valid marker exists. */
int configStoreGetActiveSlot(void);
esp_err_t configStoreSetActiveSlot(uint8_t slot);
