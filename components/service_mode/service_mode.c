#include "service_mode.h"

#include <stdint.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "motors.h"
#include "param.h"
#include "system.h"
#include "service_http.h"
#include "service_wifi.h"

#define SERVICE_ENTRY_GPIO CONFIG_EXT01_PIN
#define SERVICE_ENTRY_GPIO_ALT 0
#define SERVICE_HOLD_MS 3000U
#define SERVICE_POLL_MS 100U

static const char *TAG = "SERVICE";

/* Written by the CRTP param "system.service" (1 = request service mode). */
static volatile uint8_t s_serviceRequest;

PARAM_GROUP_START(system)
PARAM_ADD(PARAM_UINT8, service, &s_serviceRequest)
PARAM_GROUP_STOP(system)

static bool serviceButtonPressed(void)
{
    return gpio_get_level(SERVICE_ENTRY_GPIO) == 0 ||
           gpio_get_level(SERVICE_ENTRY_GPIO_ALT) == 0;
}

static void serviceEntryTask(void *arg)
{
    (void)arg;
    uint32_t held_ms = 0;

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(SERVICE_POLL_MS));

        if (s_serviceRequest != 0) {
            s_serviceRequest = 0;
            if (!systemIsArmed() && motorsAreIdle()) {
                ESP_LOGI(TAG, "service command received");
                serviceModeRequest();
                esp_restart();
            } else {
                ESP_LOGW(TAG, "service command ignored (armed or motors active)");
            }
        }

        if (serviceButtonPressed()) {
            if (held_ms == 0) {
                ESP_LOGI(TAG, "service button down");
            }
            if (held_ms < SERVICE_HOLD_MS) {
                held_ms += SERVICE_POLL_MS;
            }
            if (held_ms >= SERVICE_HOLD_MS &&
                !systemIsArmed() &&
                motorsAreIdle()) {
                ESP_LOGI(TAG, "service entry triggered");
                serviceModeRequest();
                esp_restart();
            }
        } else {
            if (held_ms != 0) {
                ESP_LOGI(TAG, "service button up");
            }
            held_ms = 0;
        }
    }
}

void serviceModeEntryInit(void)
{
    const uint64_t mask = (1ULL << SERVICE_ENTRY_GPIO) |
                          (1ULL << SERVICE_ENTRY_GPIO_ALT);
    const gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);

    if (xTaskCreate(serviceEntryTask, "SERVICE_ENTRY", 2048, NULL, 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "cannot start service entry task");
    }
}

void serviceModeStart(void)
{
    ESP_LOGI(TAG, "SERVICE MODE");
    ESP_ERROR_CHECK(serviceWifiStart());
    ESP_ERROR_CHECK(serviceHttpStart());
    ESP_LOGI(TAG, "Free heap after HTTP start: %u", (unsigned)esp_get_free_heap_size());

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
