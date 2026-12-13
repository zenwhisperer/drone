#pragma once

#include <stdbool.h>
#include <stdint.h>

void armStateInit(void);
void armStateOnThrottle(uint16_t thrust, bool thrustLocked, uint32_t tick);
void armStateTick(uint32_t tick);
bool armStateIsArmed(void);
void armStateForceDisarm(void);
