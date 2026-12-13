#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 1S LiPo curve used by the ESP-Drone PM code (3.00 V = 0%, 4.10 V = 90%).
 * Values above 4.10 V are still reported as 90% to match pm.batteryLevel. */
uint8_t batteryPercentFromVoltage(float voltage);
bool batteryVoltageLow(float voltage);
bool batteryVoltageCritical(float voltage);
