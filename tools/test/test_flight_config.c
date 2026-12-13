#include <math.h>
#include <stdio.h>
#include <string.h>

#include "flight_config.h"

static int failures;

#define CHECK(name, cond) do { \
    if (cond) { \
        printf("PASS %s\n", name); \
    } else { \
        failures++; \
        printf("FAIL %s\n", name); \
    } \
} while (0)

int main(void)
{
    flight_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.trim_roll = 1.5f;
    cfg.x_mode = 1;

    CHECK("no config before set", flightConfigGet() == NULL);
    flightConfigSet(&cfg);
    CHECK("config pointer stored", flightConfigGet() == &cfg);
    CHECK("config trim visible", flightConfigGet()->trim_roll == 1.5f);

    CHECK("angle inside limit", flightConfigClampAngle(10.0f, 30.0f) == 10.0f);
    CHECK("angle positive limit", flightConfigClampAngle(45.0f, 30.0f) == 30.0f);
    CHECK("angle negative limit", flightConfigClampAngle(-45.0f, 30.0f) == -30.0f);
    CHECK("angle zero limit", flightConfigClampAngle(10.0f, 0.0f) == 0.0f);
    CHECK("angle NaN", flightConfigClampAngle(NAN, 30.0f) == 0.0f);
    CHECK("angle infinite limit", flightConfigClampAngle(10.0f, INFINITY) == 0.0f);

    CHECK("rate inside limit", flightConfigClampRate(45.0f, 90.0f) == 45.0f);
    CHECK("rate positive limit", flightConfigClampRate(120.0f, 90.0f) == 90.0f);
    CHECK("rate negative limit", flightConfigClampRate(-120.0f, 90.0f) == -90.0f);
    CHECK("rate NaN", flightConfigClampRate(NAN, 90.0f) == 0.0f);
    CHECK("trim adds offset", flightConfigTrimAngle(10.0f, 3.0f, 20.0f) == 13.0f);
    CHECK("trim clamps positive", flightConfigTrimAngle(19.0f, 3.0f, 20.0f) == 20.0f);
    CHECK("trim clamps negative", flightConfigTrimAngle(-19.0f, -3.0f, 20.0f) == -20.0f);
    CHECK("trim NaN is zero", flightConfigTrimAngle(10.0f, NAN, 20.0f) == 0.0f);

    CHECK("thrust inside range", flightConfigClampThrust(30000.0f, 1000.0f, 60000.0f) == 30000.0f);
    CHECK("thrust above max", flightConfigClampThrust(70000.0f, 1000.0f, 60000.0f) == 60000.0f);
    CHECK("thrust below min is zero", flightConfigClampThrust(500.0f, 1000.0f, 60000.0f) == 0.0f);
    CHECK("thrust NaN is zero", flightConfigClampThrust(NAN, 1000.0f, 60000.0f) == 0.0f);
    CHECK("thrust bad range is zero", flightConfigClampThrust(30000.0f, 60000.0f, 1000.0f) == 0.0f);

    flightConfigSet(NULL);
    CHECK("config can be cleared", flightConfigGet() == NULL);
    const flight_config_t *def = flightConfigGetOrDefault();
    CHECK("default config is available", def != NULL);
    CHECK("default angle limit", def->max_angle == 30.0f);
    CHECK("default yaw limit", def->max_yaw_rate == 90.0f);
    CHECK("default thrust range", def->min_thrust == 1000.0f &&
                                 def->max_thrust == 60000.0f);
    CHECK("default X mode", def->x_mode == 1);

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
