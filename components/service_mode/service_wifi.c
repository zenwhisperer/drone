#include "service_wifi.h"

#include <string.h>
#include <stdio.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "lwip/ip_addr.h"
#include "nvs_flash.h"

#include "wifi_manager.h"

#define SERVICE_AP_PASSWORD "12345678"
#define SERVICE_AP_IP "192.168.43.42"

static const char *TAG = "SERVICE_WIFI";

esp_err_t serviceWifiStart(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    ESP_ERROR_CHECK(wifiManagerInit());

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    uint8_t mac[6] = {0};
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_AP, mac));

    char ssid[32] = {0};
    snprintf(ssid, sizeof(ssid), "ESP-DRONE-OTA_%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    wifi_config_t ap_config = {
        .ap = {
            .channel = 6,
            .max_connection = 3,
            .authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    const size_t ssid_len = strnlen(ssid, sizeof(ssid));
    memcpy(ap_config.ap.ssid, ssid, ssid_len);
    ap_config.ap.ssid_len = ssid_len;
    memcpy(ap_config.ap.password, SERVICE_AP_PASSWORD, sizeof(SERVICE_AP_PASSWORD));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    wifi_config_t sta_clear = {0};
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_clear));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_netif_ip_info_t ip_info = {
        .ip.addr = ipaddr_addr(SERVICE_AP_IP),
        .netmask.addr = ipaddr_addr("255.255.255.0"),
        .gw.addr = ipaddr_addr(SERVICE_AP_IP),
    };
    ESP_ERROR_CHECK(esp_netif_dhcps_stop(ap_netif));
    ESP_ERROR_CHECK(esp_netif_set_ip_info(ap_netif, &ip_info));
    ESP_ERROR_CHECK(esp_netif_dhcps_start(ap_netif));

    esp_err_t err = wifiManagerStart();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "STA manager not started: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "OTA AP SSID=%s password=%s url=http://%s/",
             ssid, SERVICE_AP_PASSWORD, SERVICE_AP_IP);
    return ESP_OK;
}
