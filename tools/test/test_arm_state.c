#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "arm_state.h"

int main(void)
{
    armStateInit();
    assert(!armStateIsArmed());

    armStateOnThrottle(0, false, 0);
    assert(!armStateIsArmed());

    armStateOnThrottle(1000, false, 100);
    assert(armStateIsArmed());

    armStateOnThrottle(0, false, 200);
    armStateTick(1199);
    assert(armStateIsArmed());   /* less than 1 s at zero */
    armStateTick(1200);
    assert(!armStateIsArmed());  /* exactly 1 s at zero */

    armStateOnThrottle(1000, false, 2000);
    assert(armStateIsArmed());
    armStateForceDisarm();
    assert(!armStateIsArmed());

    /* Locked throttle must never arm. */
    armStateInit();
    armStateOnThrottle(1000, true, 10);
    assert(!armStateIsArmed());

    return 0;
}
