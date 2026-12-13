#pragma once

#include <stddef.h>

#include "esp_err.h"

/* Validate the app descriptor before starting (and erasing) the target slot. */
esp_err_t otaUpdateCheckImage(const void *data, size_t len);

esp_err_t otaUpdateBegin(size_t total_size);
esp_err_t otaUpdateWrite(const void *data, size_t len);
esp_err_t otaUpdateEnd(void);
void otaUpdateAbort(void);

/* Cancel bootloader rollback once the new image has passed self-test. */
void otaUpdateConfirmBoot(void);
