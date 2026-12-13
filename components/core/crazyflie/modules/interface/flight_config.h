#pragma once

#include <stdint.h>

typedef struct {
    float att_kp[3];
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
} flight_config_t;

/* Pointer to the boot-time configuration (owned by app_main), or NULL. */
const flight_config_t *flightConfigGet(void);
/* Never NULL: falls back to safe compiled defaults. */
const flight_config_t *flightConfigGetOrDefault(void);
void flightConfigSet(const flight_config_t *cfg);

float flightConfigClampAngle(float angle, float limit);
float flightConfigClampRate(float rate, float limit);
float flightConfigTrimAngle(float desired, float trim, float limit);
float flightConfigClampThrust(float thrust, float min, float max);
