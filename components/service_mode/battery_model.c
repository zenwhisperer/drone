#include "battery_model.h"

#include <math.h>

#define BATTERY_POINTS 10

static const float kVoltage[BATTERY_POINTS] = {
    3.00f, 3.78f, 3.83f, 3.87f, 3.89f,
    3.92f, 3.96f, 4.00f, 4.04f, 4.10f,
};

static const uint8_t kPercent[BATTERY_POINTS] = {
    0, 10, 20, 30, 40, 50, 60, 70, 80, 90,
};

uint8_t batteryPercentFromVoltage(float voltage)
{
    if (!isfinite(voltage) || voltage <= kVoltage[0]) {
        return 0;
    }
    if (voltage >= kVoltage[BATTERY_POINTS - 1]) {
        return kPercent[BATTERY_POINTS - 1];
    }

    for (int i = 1; i < BATTERY_POINTS; i++) {
        if (voltage <= kVoltage[i]) {
            const float span = kVoltage[i] - kVoltage[i - 1];
            const float fraction = (voltage - kVoltage[i - 1]) / span;
            const float value = kPercent[i - 1] +
                                fraction * (kPercent[i] - kPercent[i - 1]);
            return (uint8_t)(value + 0.5f);
        }
    }
    return kPercent[BATTERY_POINTS - 1];
}

bool batteryVoltageLow(float voltage)
{
    return isfinite(voltage) && voltage < 3.20f;
}

bool batteryVoltageCritical(float voltage)
{
    return isfinite(voltage) && voltage < 3.00f;
}
