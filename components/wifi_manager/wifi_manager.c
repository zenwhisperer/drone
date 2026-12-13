#include <string.h>

#include "wifi_manager.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "sdkconfig.h"

#define WIFI_CFG_PARTITION "wifi_cfg"
#define WIFI_CFG_NAMESPACE "wifi"
#define WIFI_CFG_KEY "profiles"
#define WIFI_LED_GPIO CONFIG_LED_PIN_GREEN
#define WIFI_MANAGER_TASK_STACK 4096
#define WIFI_MANAGER_TASK_PRI 2
#define WIFI_CONNECT_TIMEOUT_MS 15000
#define WIFI_RETRY_DELAY_MS 5000
#define WIFI_SCAN_MAX_AP 10

static const char *TAG = "WIFI_MGR";

static wifi_profiles_t *s_profiles;
static wifi_state_t s_state = WIFI_STATE_OFF;
static volatile bool s_connected;
static volatile bool s_reload;
static TickType_t s_reload_at;
static bool s_started;
static bool s_nvs_open;
static nvs_handle_t s_nvs;
static wifi_manager_flight_active_fn s_flight_active;
static volatile bool s_paused;
static volatile bool s_radio_busy;
static bool s_events_registered;

static bool radioAllowed(void)
{
    if (s_paused) {
        return false;
    }
    return s_flight_active == NULL || !s_flight_active();
}

void wifiManagerSetFlightActiveCallback(wifi_manager_flight_active_fn cb)
{
    s_flight_active = cb;
}

void wifiManagerPause(bool pause)
{
    s_paused = pause;
    if (pause) {
        /* Let an in-progress scan finish before the caller starts OTA. */
        for (int i = 0; i < 40 && s_radio_busy; i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

static void wifiLedSet(bool on)
{
    gpio_set_level(WIFI_LED_GPIO, on ? 1 : 0);
}

static void wifiLedInit(void)
{
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << WIFI_LED_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    wifiLedSet(false);
}

static void wifiLedBlinkError(void)
{
    for (int i = 0; i < 3; i++) {
        wifiLedSet(true);
        vTaskDelay(pdMS_TO_TICKS(100));
        wifiLedSet(false);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static bool connectedSsidIsManaged(void)
{
    if (s_profiles == NULL) {
        return false;
    }

    wifi_ap_record_t ap = {0};
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return false;
    }

    for (size_t i = 0; i < s_profiles->count; i++) {
        const wifi_profile_t *profile = &s_profiles->profiles[i];
        if (profile->enabled &&
            strncmp((const char *)ap.ssid, profile->ssid,
                    WIFI_SSID_MAX_LEN) == 0) {
            return true;
        }
    }
    return false;
}

static void wifiEvent(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        s_state = WIFI_STATE_CONNECTING;
        ESP_LOGW(TAG, "STA disconnected");
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *)data;
        if (!connectedSsidIsManaged()) {
            ESP_LOGW(TAG, "connected to an unmanaged SSID; disconnecting");
            s_connected = false;
            s_state = WIFI_STATE_CONNECTING;
            esp_wifi_disconnect();
            return;
        }
        ESP_LOGI(TAG, "STA IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_connected = true;
        s_state = WIFI_STATE_CONNECTED;
    }
}

static bool wifiScanAndConnect(const size_t *order, size_t count)
{
    if (count == 0) {
        return false;
    }

    s_radio_busy = true;
    wifi_scan_config_t scan = {0};
    if (esp_wifi_scan_start(&scan, true) != ESP_OK) {
        s_radio_busy = false;
        ESP_LOGW(TAG, "scan failed");
        return false;
    }

    wifi_ap_record_t aps[WIFI_SCAN_MAX_AP] = {0};
    uint16_t ap_count = WIFI_SCAN_MAX_AP;
    if (esp_wifi_scan_get_ap_records(&ap_count, aps) != ESP_OK) {
        s_radio_busy = false;
        ESP_LOGW(TAG, "get scan records failed");
        return false;
    }

    for (size_t i = 0; i < count; i++) {
        const wifi_profile_t *profile = &s_profiles->profiles[order[i]];
        bool found = false;
        for (uint16_t j = 0; j < ap_count; j++) {
            if (strncmp((const char *)aps[j].ssid, profile->ssid,
                        WIFI_SSID_MAX_LEN) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            continue;
        }
        if (!radioAllowed()) {
            s_radio_busy = false;
            return false;
        }

        wifi_config_t config = {0};
        const size_t ssid_len = strnlen(profile->ssid, WIFI_SSID_MAX_LEN);
        const size_t pass_len = strnlen(profile->password, WIFI_PASSWORD_MAX_LEN);
        memcpy(config.sta.ssid, profile->ssid, ssid_len);
        memcpy(config.sta.password, profile->password, pass_len);
        config.sta.threshold.authmode =
            profile->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

        if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) {
            ESP_LOGW(TAG, "set STA config failed for %s", profile->ssid);
            continue;
        }

        ESP_LOGI(TAG, "connecting to %s", profile->ssid);
        s_radio_busy = false;
        if (esp_wifi_connect() == ESP_OK) {
            return true;
        }
    }

    s_radio_busy = false;
    return false;
}

static bool wifiWaitConnected(uint32_t timeout_ms)
{
    bool led = false;
    for (uint32_t elapsed = 0; elapsed < timeout_ms; elapsed += 500) {
        if (s_connected) {
            return true;
        }
        if (!radioAllowed()) {
            return false;
        }
        led = !led;
        wifiLedSet(led);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return s_connected;
}

static void wifiManagerTask(void *arg)
{
    (void)arg;

    bool gated = false;
    for (;;) {
        if (!radioAllowed()) {
            /* Never scan/switch channels while armed or during an OTA. Keep an
             * existing association, but do not disturb the SoftAP link. */
            if (!gated) {
                ESP_LOGI(TAG, "radio gated while armed/paused");
                gated = true;
            }
            s_state = s_connected ? WIFI_STATE_CONNECTED : WIFI_STATE_OFF;
            wifiLedSet(s_connected);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        gated = false;

        if (s_profiles == NULL) {
            s_state = WIFI_STATE_OFF;
            wifiLedSet(false);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        if (s_reload && xTaskGetTickCount() >= s_reload_at) {
            s_reload = false;
            s_connected = false;
            s_state = WIFI_STATE_CONNECTING;
            esp_wifi_disconnect();
        }

        size_t order[WIFI_PROFILE_MAX] = {0};
        const size_t count = wifiProfileSort(s_profiles->profiles,
                                             s_profiles->count,
                                             order, WIFI_PROFILE_MAX);
        if (count == 0) {
            s_state = WIFI_STATE_OFF;
            wifiLedSet(false);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        if (s_connected) {
            s_state = WIFI_STATE_CONNECTED;
            wifiLedSet(true);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        s_state = WIFI_STATE_CONNECTING;
        s_connected = false;
        esp_wifi_disconnect();

        if (wifiScanAndConnect(order, count) &&
            wifiWaitConnected(WIFI_CONNECT_TIMEOUT_MS)) {
            s_state = WIFI_STATE_CONNECTED;
            wifiLedSet(true);
            continue;
        }

        if (!radioAllowed()) {
            continue;
        }

        s_state = WIFI_STATE_ERROR;
        wifiLedBlinkError();
        vTaskDelay(pdMS_TO_TICKS(WIFI_RETRY_DELAY_MS));
    }
}

esp_err_t wifiManagerInit(void)
{
    esp_err_t err = nvs_flash_init_partition(WIFI_CFG_PARTITION);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase_partition(WIFI_CFG_PARTITION));
        err = nvs_flash_init_partition(WIFI_CFG_PARTITION);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "wifi_cfg NVS init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = nvs_open_from_partition(WIFI_CFG_PARTITION, WIFI_CFG_NAMESPACE,
                                  NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "wifi_cfg NVS open failed: %s", esp_err_to_name(err));
        return err;
    }
    s_nvs_open = true;

    if (s_profiles == NULL) {
        s_profiles = calloc(1, sizeof(*s_profiles));
        if (s_profiles == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    size_t length = sizeof(*s_profiles);
    err = nvs_get_blob(s_nvs, WIFI_CFG_KEY, s_profiles, &length);
    if (err != ESP_OK || length != sizeof(*s_profiles) ||
        s_profiles->count > WIFI_PROFILE_MAX) {
        memset(s_profiles, 0, sizeof(*s_profiles));
    }

    for (size_t i = 0; i < WIFI_PROFILE_MAX; i++) {
        s_profiles->profiles[i].ssid[WIFI_SSID_MAX_LEN] = '\0';
        s_profiles->profiles[i].password[WIFI_PASSWORD_MAX_LEN] = '\0';
    }

    if (!s_events_registered) {
        err = esp_event_handler_instance_register(
            WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &wifiEvent, NULL, NULL);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "STA event handler failed: %s", esp_err_to_name(err));
            return err;
        }
        err = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &wifiEvent, NULL, NULL);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "IP event handler failed: %s", esp_err_to_name(err));
            return err;
        }
        s_events_registered = true;
    }

    ESP_LOGI(TAG, "loaded %u wifi profiles", s_profiles->count);
    return ESP_OK;
}

esp_err_t wifiManagerStart(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (!s_nvs_open || s_profiles == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    wifiLedInit();

    if (xTaskCreate(wifiManagerTask, "WIFI_MGR", WIFI_MANAGER_TASK_STACK,
                    NULL, WIFI_MANAGER_TASK_PRI, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    s_started = true;
    return ESP_OK;
}

wifi_state_t wifiManagerGetState(void)
{
    return s_state;
}

esp_err_t wifiManagerSetProfiles(const wifi_profile_t *profiles, size_t count)
{
    if (profiles == NULL || count > WIFI_PROFILE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_nvs_open) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_profiles == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(s_profiles, 0, sizeof(*s_profiles));
    s_profiles->count = (uint8_t)count;
    if (count) {
        memcpy(s_profiles->profiles, profiles, count * sizeof(wifi_profile_t));
    }
    for (size_t i = 0; i < WIFI_PROFILE_MAX; i++) {
        s_profiles->profiles[i].ssid[WIFI_SSID_MAX_LEN] = '\0';
        s_profiles->profiles[i].password[WIFI_PASSWORD_MAX_LEN] = '\0';
    }

    esp_err_t err = nvs_set_blob(s_nvs, WIFI_CFG_KEY, s_profiles,
                                 sizeof(*s_profiles));
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "saving profiles failed: %s", esp_err_to_name(err));
        return err;
    }

    if (s_started) {
        /* Let the HTTP response leave before dropping the STA link. */
        s_reload_at = xTaskGetTickCount() + pdMS_TO_TICKS(1000);
        s_reload = true;
    }
    return ESP_OK;
}

size_t wifiManagerGetProfiles(wifi_profile_t *out, size_t max)
{
    if (out == NULL || max == 0 || s_profiles == NULL) {
        return 0;
    }
    const size_t count = s_profiles->count < max ? s_profiles->count : max;
    memcpy(out, s_profiles->profiles, count * sizeof(wifi_profile_t));
    return count;
}
