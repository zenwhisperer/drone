idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       REQUIRES service_mode
                       PRIV_REQUIRES platform crazyflie nvs_flash wifi_manager
                       LDFRAGMENTS linker_fragment.lf)