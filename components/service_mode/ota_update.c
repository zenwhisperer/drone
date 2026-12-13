#include "ota_update.h"

#include <stdlib.h>
#include <string.h>

#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_task_wdt.h"

#include "config_store.h"

#define OTA_HEADER_BUFFER 512
#define OTA_DESC_OFFSET 0x20

static const char *TAG = "OTA_UPDATE";
static esp_ota_handle_t s_handle;
static const esp_partition_t *s_target;
static size_t s_total;
static size_t s_received;
static uint8_t *s_header;
static size_t s_header_len;
static bool s_in_progress;
static bool s_contract_ok;

static void otaFreeHeader(void)
{
    free(s_header);
    s_header = NULL;
}

static const esp_partition_t *selectTarget(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *target = NULL;
    const int active = configStoreGetActiveSlot();

    if (active == 0 || active == 1) {
        const esp_partition_subtype_t subtype =
            (active == 0) ? ESP_PARTITION_SUBTYPE_APP_OTA_1
                          : ESP_PARTITION_SUBTYPE_APP_OTA_0;
        target = esp_partition_find_first(ESP_PARTITION_TYPE_APP, subtype, NULL);
    }

    if (target == NULL || target == running) {
        target = esp_ota_get_next_update_partition(NULL);
    }
    if (target == running) {
        target = NULL;
    }
    return target;
}

static bool descriptorFieldEquals(const char *field, size_t field_size,
                                  const char *expected)
{
    char buffer[33];
    const size_t len = strnlen(field, field_size);
    if (len >= sizeof(buffer)) {
        return false;
    }
    memcpy(buffer, field, len);
    buffer[len] = '\0';
    return strcmp(buffer, expected) == 0;
}

static bool descriptorFieldContains(const char *field, size_t field_size,
                                    const char *needle)
{
    char buffer[33];
    size_t len = strnlen(field, field_size);
    if (len >= sizeof(buffer)) {
        len = sizeof(buffer) - 1;
    }
    memcpy(buffer, field, len);
    buffer[len] = '\0';
    return strstr(buffer, needle) != NULL;
}

esp_err_t otaUpdateCheckImage(const void *data, size_t len)
{
    if (data == NULL ||
        len < OTA_DESC_OFFSET + sizeof(esp_app_desc_t)) {
        return ESP_ERR_INVALID_SIZE;
    }

    const esp_app_desc_t *desc =
        (const esp_app_desc_t *)((const uint8_t *)data + OTA_DESC_OFFSET);
    if (desc->magic_word != ESP_APP_DESC_MAGIC_WORD) {
        ESP_LOGW(TAG, "bad app descriptor magic");
        return ESP_ERR_INVALID_ARG;
    }
    if (!descriptorFieldEquals((const char *)desc->project_name,
                               sizeof(desc->project_name), "ESPDrone")) {
        ESP_LOGW(TAG, "unexpected project name");
        return ESP_ERR_INVALID_ARG;
    }
    if (!descriptorFieldContains((const char *)desc->version,
                                 sizeof(desc->version), "ota")) {
        ESP_LOGW(TAG, "image version lacks ota marker");
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

static esp_err_t checkImageContract(void)
{
    esp_err_t err = otaUpdateCheckImage(s_header, s_header_len);
    if (err != ESP_OK) {
        return err;
    }

    const esp_app_desc_t *desc =
        (const esp_app_desc_t *)(s_header + OTA_DESC_OFFSET);
    s_contract_ok = true;
    ESP_LOGI(TAG, "OTA image %.32s %.32s accepted",
             desc->project_name, desc->version);
    return ESP_OK;
}

esp_err_t otaUpdateBegin(size_t total_size)
{
    if (s_in_progress || total_size == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t running_state;
    if (running != NULL &&
        esp_ota_get_state_partition(running, &running_state) == ESP_OK &&
        running_state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "running image is pending verification; reboot first");
        return ESP_ERR_INVALID_STATE;
    }

    s_target = selectTarget();
    if (s_target == NULL) {
        ESP_LOGE(TAG, "no inactive OTA partition");
        return ESP_ERR_NOT_FOUND;
    }
    if (total_size > s_target->size) {
        ESP_LOGE(TAG, "image too large: %u > %u", (unsigned)total_size,
                 (unsigned)s_target->size);
        return ESP_ERR_INVALID_SIZE;
    }

    esp_err_t err = esp_ota_begin(s_target, total_size, &s_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        return err;
    }

    s_header = malloc(OTA_HEADER_BUFFER);
    if (s_header == NULL) {
        esp_ota_abort(s_handle);
        return ESP_ERR_NO_MEM;
    }

    s_total = total_size;
    s_received = 0;
    s_header_len = 0;
    s_contract_ok = false;
    s_in_progress = true;
    ESP_LOGI(TAG, "writing to %s (%u bytes)", s_target->label,
             (unsigned)total_size);
    return ESP_OK;
}

esp_err_t otaUpdateWrite(const void *data, size_t len)
{
    if (!s_in_progress || !s_header || data == NULL || len == 0 ||
        s_received + len > s_total) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_header_len < OTA_HEADER_BUFFER) {
        size_t copy = OTA_HEADER_BUFFER - s_header_len;
        if (copy > len) {
            copy = len;
        }
        memcpy(s_header + s_header_len, data, copy);
        s_header_len += copy;
        if (!s_contract_ok && s_header_len >= OTA_DESC_OFFSET + sizeof(esp_app_desc_t)) {
            esp_err_t err = checkImageContract();
            if (err != ESP_OK) {
                otaUpdateAbort();
                return err;
            }
        }
    }

    esp_err_t err = esp_ota_write(s_handle, data, len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_write failed: %s", esp_err_to_name(err));
        otaUpdateAbort();
        return err;
    }
    esp_task_wdt_reset();
    s_received += len;
    return ESP_OK;
}

esp_err_t otaUpdateEnd(void)
{
    if (!s_in_progress) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_contract_ok) {
        otaUpdateAbort();
        return ESP_ERR_INVALID_ARG;
    }
    if (s_received != s_total) {
        ESP_LOGE(TAG, "short image: %u/%u", (unsigned)s_received,
                 (unsigned)s_total);
        otaUpdateAbort();
        return ESP_ERR_INVALID_SIZE;
    }

    esp_err_t err = esp_ota_end(s_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
        s_in_progress = false;
        otaFreeHeader();
        return err;
    }

    err = esp_ota_set_boot_partition(s_target);
    s_in_progress = false;
    otaFreeHeader();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "set boot partition failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "OTA complete; boot target=%s", s_target->label);
    return ESP_OK;
}

void otaUpdateAbort(void)
{
    if (s_in_progress) {
        esp_ota_abort(s_handle);
    }
    s_in_progress = false;
    s_contract_ok = false;
    s_header_len = 0;
    s_received = 0;
    otaFreeHeader();
}

static int runningSlot(const esp_partition_t *running)
{
    if (running == NULL) {
        return -1;
    }
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
        return 0;
    }
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) {
        return 1;
    }
    return -1;
}

void otaUpdateConfirmBoot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const int slot = runningSlot(running);
    if (slot < 0) {
        return;
    }

    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "confirm OTA image failed: %s", esp_err_to_name(err));
            return;
        }
        ESP_LOGI(TAG, "OTA image confirmed on %s", running->label);
    }

    if (configStoreInit() == ESP_OK &&
        configStoreGetActiveSlot() != slot &&
        configStoreSetActiveSlot((uint8_t)slot) == ESP_OK) {
        ESP_LOGI(TAG, "active flight slot %d", slot);
    }
}
