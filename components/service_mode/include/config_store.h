#pragma once

#include <stdint.h>

#include "esp_err.h"

#define DRONE_CONFIG_MAGIC 0x44524F4EU /* "DRON" */
#define DRONE_CONFIG_VERSION 1
#define DRONE_AUTH_PASSWORD_MAX 32

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;

    float att_kp[3];   /* roll, pitch, yaw */
    float att_ki[3];
    float att_kd[3];
    float rate_kp[3];
    float rate_ki[3];
    float rate_kd[3];

    float trim_roll;
    float trim_pitch;

    float max_angle;
    float max_yaw_rate;
    float max_thrust;
    float min_thrust;
    uint8_t x_mode;

    char auth_password[DRONE_AUTH_PASSWORD_MAX + 1];
} drone_config_t;

esp_err_t configStoreInit(void);
void configStoreDefaults(drone_config_t *out);
esp_err_t configStoreLoad(drone_config_t *out);
esp_err_t configStoreSave(const drone_config_t *in);

/* Returns 0/1, or -1 when no valid marker exists. */
int configStoreGetActiveSlot(void);
esp_err_t configStoreSetActiveSlot(uint8_t slot);
