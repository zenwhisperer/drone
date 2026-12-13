idf_component_register(SRCS "service_mode.c" "service_flag.c" "service_wifi.c" "service_http.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_http_server app_update nvs_flash esp_wifi esp_netif wifi_manager crazyflie motors esp_driver_gpio esp_system)
