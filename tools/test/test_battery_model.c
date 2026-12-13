#include <math.h>
#include <stdio.h>

#include "battery_model.h"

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
    CHECK("3.00 V -> 0%", batteryPercentFromVoltage(3.00f) == 0);
    CHECK("3.78 V -> 10%", batteryPercentFromVoltage(3.78f) == 10);
    CHECK("3.89 V -> 40%", batteryPercentFromVoltage(3.89f) == 40);
    CHECK("4.10 V -> 90%", batteryPercentFromVoltage(4.10f) == 90);
    CHECK("above table -> 90%", batteryPercentFromVoltage(4.20f) == 90);
    CHECK("below table -> 0%", batteryPercentFromVoltage(2.90f) == 0);
    CHECK("NaN -> 0%", batteryPercentFromVoltage(NAN) == 0);
    CHECK("3.805 V interpolates to 15%",
          batteryPercentFromVoltage(3.805f) == 15);

    CHECK("3.19 V is low", batteryVoltageLow(3.19f));
    CHECK("3.20 V is not low", !batteryVoltageLow(3.20f));
    CHECK("2.99 V is critical", batteryVoltageCritical(2.99f));
    CHECK("3.00 V is not critical", !batteryVoltageCritical(3.00f));
    CHECK("NaN is not low", !batteryVoltageLow(NAN));

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
