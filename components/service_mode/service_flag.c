#include "service_mode.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#define SERVICE_NVS_NAMESPACE "service"
#define SERVICE_NVS_KEY "ota_mode"

static const char *TAG = "SERVICE_FLAG";

bool serviceModeRequested(void)
{
    nvs_handle_t handle;
    if (nvs_open(SERVICE_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }

    uint8_t requested = 0;
    esp_err_t err = nvs_get_u8(handle, SERVICE_NVS_KEY, &requested);
    if (err == ESP_OK && requested != 0) {
        nvs_set_u8(handle, SERVICE_NVS_KEY, 0);
        nvs_commit(handle);
        ESP_LOGI(TAG, "consumed one-shot service-mode flag");
    }
    nvs_close(handle);

    return err == ESP_OK && requested != 0;
}

void serviceModeRequest(void)
{
    nvs_handle_t handle;
    if (nvs_open(SERVICE_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGE(TAG, "cannot open service NVS");
        return;
    }

    nvs_set_u8(handle, SERVICE_NVS_KEY, 1);
    nvs_commit(handle);
    nvs_close(handle);
    ESP_LOGI(TAG, "service-mode requested; restarting");
}
