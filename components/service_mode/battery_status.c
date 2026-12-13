#include "battery_status.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#include "adc_esp32.h"
#include "battery_model.h"
#include "sdkconfig.h"

bool batteryStatusRead(battery_status_t *out)
{
    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    adcInit();
    const float pin_voltage = analogReadVoltage(CONFIG_ADC1_PIN);
    if (!isfinite(pin_voltage) || pin_voltage < 0.05f) {
        return false;
    }

    /* The board divides VBAT by 2 before GPIO2. */
    const float voltage = pin_voltage * 2.0f;
    if (!isfinite(voltage) || voltage < 0.5f || voltage > 5.0f) {
        return false;
    }

    out->valid = true;
    out->voltage = voltage;
    out->millivolts = (uint16_t)lroundf(voltage * 1000.0f);
    out->percent = batteryPercentFromVoltage(voltage);
    out->low = batteryVoltageLow(voltage);
    out->critical = batteryVoltageCritical(voltage);
    return true;
}
