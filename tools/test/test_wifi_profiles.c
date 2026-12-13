#include <assert.h>
#include <stdbool.h>
#include <stddef.h>

#include "wifi_profile_store.h"

int main(void)
{
    wifi_profile_t profiles[3] = {
        {.ssid = "C", .priority = 2, .enabled = true},
        {.ssid = "A", .priority = 0, .enabled = true},
        {.ssid = "B", .priority = 1, .enabled = false},
    };
    size_t order[3] = {0};

    size_t count = wifiProfileSort(profiles, 3, order, 3);
    assert(count == 2);
    assert(order[0] == 1); /* A, priority 0 */
    assert(order[1] == 0); /* C, priority 2 */

    profiles[1].enabled = false;
    count = wifiProfileSort(profiles, 3, order, 3);
    assert(count == 1);
    assert(order[0] == 0);

    count = wifiProfileSort(profiles, 3, order, 1);
    assert(count <= 1);

    for (size_t i = 0; i < 3; i++) {
        profiles[i].enabled = false;
    }
    count = wifiProfileSort(profiles, 3, order, 3);
    assert(count == 0);

    return 0;
}
