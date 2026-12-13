#pragma once

#include <stdbool.h>
#include <stdint.h>

void armStateInit(void);
/* now_ms must come from one timebase; the stabilizer task is the only caller. */
void armStateOnThrottle(uint16_t thrust, bool thrustLocked, uint32_t now_ms);
void armStateTick(uint32_t now_ms);
bool armStateIsArmed(void);
void armStateForceDisarm(void);
