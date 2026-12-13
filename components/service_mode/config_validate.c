#include "config_validate.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

static bool finiteInRange(float value, float min, float max)
{
    return isfinite(value) && value >= min && value <= max;
}

bool configValidate(const drone_config_t *cfg)
{
    if (cfg == NULL ||
        cfg->magic != DRONE_CONFIG_MAGIC ||
        cfg->version != DRONE_CONFIG_VERSION) {
        return false;
    }

    for (int i = 0; i < 3; i++) {
        if (!finiteInRange(cfg->att_kp[i], 0, 1000) ||
            !finiteInRange(cfg->att_ki[i], 0, 1000) ||
            !finiteInRange(cfg->att_kd[i], 0, 1000) ||
            !finiteInRange(cfg->rate_kp[i], 0, 5000) ||
            !finiteInRange(cfg->rate_ki[i], 0, 5000) ||
            !finiteInRange(cfg->rate_kd[i], 0, 1000)) {
            return false;
        }
    }

    if (!finiteInRange(cfg->trim_roll, -20, 20) ||
        !finiteInRange(cfg->trim_pitch, -20, 20) ||
        !finiteInRange(cfg->max_angle, 0, 45) ||
        !finiteInRange(cfg->max_yaw_rate, 0, 360) ||
        !finiteInRange(cfg->max_thrust, 0, 60000) ||
        !finiteInRange(cfg->min_thrust, 0, cfg->max_thrust) ||
        (cfg->x_mode != 0 && cfg->x_mode != 1)) {
        return false;
    }

    return cfg->auth_password[0] != '\0' &&
           memchr(cfg->auth_password, '\0', sizeof(cfg->auth_password)) != NULL;
}
