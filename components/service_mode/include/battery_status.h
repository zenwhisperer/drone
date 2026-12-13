#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool valid;
    float voltage;      /* volts, 1S pack */
    uint16_t millivolts;
    uint8_t percent;    /* 0..90, same curve as pm.batteryLevel */
    bool low;           /* < 3.20 V */
    bool critical;      /* < 3.00 V */
} battery_status_t;

/* Initializes the ADC on first use and reads GPIO2 (VBAT/2). */
bool batteryStatusRead(battery_status_t *out);
