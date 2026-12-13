#include "flight_config.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#include "pid.h"

static const flight_config_t *s_cfg;

static const flight_config_t kSafeDefault = {
    .att_kp = {PID_ROLL_KP, PID_PITCH_KP, PID_YAW_KP},
    .att_ki = {PID_ROLL_KI, PID_PITCH_KI, PID_YAW_KI},
    .att_kd = {PID_ROLL_KD, PID_PITCH_KD, PID_YAW_KD},
    .rate_kp = {PID_ROLL_RATE_KP, PID_PITCH_RATE_KP, PID_YAW_RATE_KP},
    .rate_ki = {PID_ROLL_RATE_KI, PID_PITCH_RATE_KI, PID_YAW_RATE_KI},
    .rate_kd = {PID_ROLL_RATE_KD, PID_PITCH_RATE_KD, PID_YAW_RATE_KD},
    .trim_roll = 0.0f,
    .trim_pitch = 0.0f,
    .max_angle = 30.0f,
    .max_yaw_rate = 90.0f,
    .max_thrust = 60000.0f,
    .min_thrust = 1000.0f,
    .x_mode = 1,
};

const flight_config_t *flightConfigGet(void)
{
    return s_cfg;
}

const flight_config_t *flightConfigGetOrDefault(void)
{
    return s_cfg != NULL ? s_cfg : &kSafeDefault;
}

void flightConfigSet(const flight_config_t *cfg)
{
    s_cfg = cfg;
}

static bool limitValid(float limit)
{
    return isfinite(limit) && limit > 0.0f;
}

static float clampSymmetric(float value, float limit)
{
    if (!isfinite(value) || !limitValid(limit)) {
        return 0.0f;
    }
    if (value > limit) {
        return limit;
    }
    if (value < -limit) {
        return -limit;
    }
    return value;
}

float flightConfigClampAngle(float angle, float limit)
{
    return clampSymmetric(angle, limit);
}

float flightConfigClampRate(float rate, float limit)
{
    return clampSymmetric(rate, limit);
}

float flightConfigTrimAngle(float desired, float trim, float limit)
{
    return flightConfigClampAngle(desired + trim, limit);
}

float flightConfigClampThrust(float thrust, float min, float max)
{
    if (!isfinite(thrust) || !isfinite(min) || !isfinite(max)) {
        return 0.0f;
    }
    if (min < 0.0f) {
        min = 0.0f;
    }
    if (max < min) {
        return 0.0f;
    }
    if (thrust < min) {
        return 0.0f;
    }
    if (thrust > max) {
        return max;
    }
    return thrust;
}
