#include "flight_config.h"

#include <math.h>
#include <stdbool.h>

static const flight_config_t *s_cfg;

const flight_config_t *flightConfigGet(void)
{
    return s_cfg;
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
