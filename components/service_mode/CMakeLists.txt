idf_component_register(SRCS "service_mode.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_http_server app_update nvs_flash esp_wifi esp_netif)
