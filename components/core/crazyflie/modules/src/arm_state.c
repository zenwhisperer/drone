#include "arm_state.h"

#define ARM_ZERO_TIMEOUT_MS 1000U

static bool armed;
static bool zeroSeen;
static bool zeroActive;
static uint32_t zeroSince;

void armStateInit(void)
{
    armed = false;
    zeroSeen = false;
    zeroActive = false;
    zeroSince = 0;
}

void armStateOnThrottle(uint16_t thrust, bool thrustLocked, uint32_t now_ms)
{
    const bool effectiveZero = thrustLocked || thrust == 0;

    if (effectiveZero) {
        if (!zeroActive) {
            zeroActive = true;
            zeroSince = now_ms;
        }
        zeroSeen = true;
        return;
    }

    zeroActive = false;
    if (zeroSeen) {
        armed = true;
    }
}

void armStateTick(uint32_t now_ms)
{
    if (!armed || !zeroActive) {
        return;
    }

    if ((uint32_t)(now_ms - zeroSince) >= ARM_ZERO_TIMEOUT_MS) {
        armed = false;
        zeroActive = false;
    }
}

bool armStateIsArmed(void)
{
    return armed;
}

void armStateForceDisarm(void)
{
    armed = false;
    zeroSeen = false;
    zeroActive = false;
}
