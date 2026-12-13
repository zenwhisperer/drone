#include <math.h>
#include <stdio.h>
#include <string.h>

#include "config_validate.h"

static int failures;

#define CHECK(name, cond) do { \
    if (cond) { \
        printf("PASS %s\n", name); \
    } else { \
        failures++; \
        printf("FAIL %s\n", name); \
    } \
} while (0)

static drone_config_t validConfig(void)
{
    drone_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.magic = DRONE_CONFIG_MAGIC;
    cfg.version = DRONE_CONFIG_VERSION;

    for (int i = 0; i < 3; i++) {
        cfg.att_kp[i] = 5.3f;
        cfg.att_ki[i] = 2.5f;
        cfg.att_kd[i] = 0.0f;
        cfg.rate_kp[i] = 190.0f;
        cfg.rate_ki[i] = 440.0f;
        cfg.rate_kd[i] = 2.6f;
    }
    cfg.trim_roll = 0.0f;
    cfg.trim_pitch = 0.0f;
    cfg.max_angle = 30.0f;
    cfg.max_yaw_rate = 90.0f;
    cfg.max_thrust = 60000.0f;
    cfg.min_thrust = 1000.0f;
    cfg.x_mode = 1;
    strcpy(cfg.auth_password, "espdrone");
    return cfg;
}

int main(void)
{
    drone_config_t cfg = validConfig();

    CHECK("valid config accepted", configValidate(&cfg));
    CHECK("NULL rejected", !configValidate(NULL));

    cfg = validConfig();
    cfg.att_kp[1] = NAN;
    CHECK("NaN PID rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.att_kp[0] = 1001.0f;
    CHECK("attitude Kp above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.rate_ki[2] = 5001.0f;
    CHECK("rate Ki above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.rate_kd[0] = -0.1f;
    CHECK("negative rate Kd rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.trim_roll = 21.0f;
    CHECK("trim above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.max_angle = 46.0f;
    CHECK("max angle above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.max_yaw_rate = 361.0f;
    CHECK("max yaw rate above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.max_thrust = 60001.0f;
    CHECK("max thrust above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.min_thrust = 60001.0f;
    CHECK("min thrust above max rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.min_thrust = 0.0f;
    CHECK("zero min thrust accepted", configValidate(&cfg));

    cfg = validConfig();
    cfg.x_mode = 2;
    CHECK("invalid x_mode rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.auth_password[0] = '\0';
    CHECK("empty password rejected", !configValidate(&cfg));

    cfg = validConfig();
    memset(cfg.auth_password, 'a', sizeof(cfg.auth_password));
    CHECK("unterminated password rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.version++;
    CHECK("wrong version rejected", !configValidate(&cfg));

    cfg = validConfig();
    cfg.magic = 0;
    CHECK("wrong magic rejected", !configValidate(&cfg));

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
