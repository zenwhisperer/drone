#include "wifi_profile_store.h"

size_t wifiProfileSort(const wifi_profile_t *in, size_t count,
                       size_t *order, size_t max)
{
    if (in == NULL || order == NULL || max == 0) {
        return 0;
    }

    size_t used = 0;
    for (size_t i = 0; i < count; i++) {
        if (!in[i].enabled) {
            continue;
        }

        size_t pos = used;
        while (pos > 0 && in[order[pos - 1]].priority > in[i].priority) {
            pos--;
        }

        if (used < max) {
            for (size_t j = used; j > pos; j--) {
                order[j] = order[j - 1];
            }
            order[pos] = i;
            used++;
        } else if (pos < max) {
            for (size_t j = max - 1; j > pos; j--) {
                order[j] = order[j - 1];
            }
            order[pos] = i;
        }
    }

    return used;
}
