#pragma once

#include <stddef.h>

#include "esp_err.h"

esp_err_t otaUpdateBegin(size_t total_size);
esp_err_t otaUpdateWrite(const void *data, size_t len);
esp_err_t otaUpdateEnd(void);
void otaUpdateAbort(void);

/* Cancel bootloader rollback once the new image has passed self-test. */
void otaUpdateConfirmBoot(void);
