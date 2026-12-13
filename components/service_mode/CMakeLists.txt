idf_component_register(SRCS "service_mode.c" "service_flag.c" "service_wifi.c"
                            "service_http.c" "config_store.c" "config_validate.c"
                            "ota_update.c" "battery_model.c" "battery_status.c"
                       INCLUDE_DIRS "include"
                       EMBED_FILES "index.html"
                       REQUIRES esp_http_server app_update esp_app_format esp_partition
                                nvs_flash esp_wifi esp_netif wifi_manager crazyflie motors adc
                                esp_driver_gpio esp_system json mbedtls)
