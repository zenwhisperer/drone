/*
 * ESP-Drone Firmware
 * 
 * Copyright 2019-2020  Espressif Systems (Shanghai) 
 * Copyright (C) 2011-2012 Bitcraze AB
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, in version 3.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/portmacro.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "stm32_legacy.h"
#include "platform.h"
#include "system.h"
#include "service_mode.h"
#include "config_store.h"
#include "flight_config.h"
#include "ota_update.h"
#include "wifi_manager.h"
#define DEBUG_MODULE "APP_MAIN"
#include "debug_cf.h"

static const char *TAG = "APP_MAIN";

static void applyStoredFlightConfig(void)
{
    drone_config_t *stored = calloc(1, sizeof(*stored));
    flight_config_t *cfg = calloc(1, sizeof(*cfg));
    if (stored == NULL || cfg == NULL) {
        ESP_LOGW(TAG, "no memory for flight config");
        free(stored);
        free(cfg);
        return;
    }

    esp_err_t err = configStoreInit();
    if (err == ESP_OK) {
        err = configStoreLoad(stored);
    }
    if (err != ESP_OK) {
        configStoreDefaults(stored);
    }

    memcpy(cfg->att_kp, stored->att_kp, sizeof(cfg->att_kp));
    memcpy(cfg->att_ki, stored->att_ki, sizeof(cfg->att_ki));
    memcpy(cfg->att_kd, stored->att_kd, sizeof(cfg->att_kd));
    memcpy(cfg->rate_kp, stored->rate_kp, sizeof(cfg->rate_kp));
    memcpy(cfg->rate_ki, stored->rate_ki, sizeof(cfg->rate_ki));
    memcpy(cfg->rate_kd, stored->rate_kd, sizeof(cfg->rate_kd));
    cfg->trim_roll = stored->trim_roll;
    cfg->trim_pitch = stored->trim_pitch;
    cfg->max_angle = stored->max_angle;
    cfg->max_yaw_rate = stored->max_yaw_rate;
    cfg->max_thrust = stored->max_thrust;
    cfg->min_thrust = stored->min_thrust;
    cfg->x_mode = stored->x_mode;

    /* Owned by the flight modules for the lifetime of this boot. */
    flightConfigSet(cfg);
    free(stored);

    ESP_LOGI(TAG, "flight config: angle=%.1f yaw=%.1f thrust=%.0f-%.0f trim=%.1f/%.1f x=%u",
             cfg->max_angle, cfg->max_yaw_rate, cfg->min_thrust, cfg->max_thrust,
             cfg->trim_roll, cfg->trim_pitch, cfg->x_mode);
}

void app_main()
{
    /*
    * Initialize the platform and Launch the system task
    * app_main will initialize and start everything
    */

    /* initialize nvs flash prepare for Wi-Fi */
    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);

    if (serviceModeRequested()) {
        serviceModeStart();
    }

    serviceModeEntryInit();
    wifiManagerSetFlightActiveCallback(systemIsArmed);
    applyStoredFlightConfig();

    /*Initialize the platform.*/
    if (platformInit() == false) {
        while (1);//if  firmware is running on the wrong hardware, Halt
    }

    /*launch the system task */
    systemLaunch();

    /* Mark a freshly OTA'd image valid only after self-test has passed.
     * If self-test fails, the bootloader will roll back on the next reset. */
    systemWaitStart();
    otaUpdateConfirmBoot();
}
