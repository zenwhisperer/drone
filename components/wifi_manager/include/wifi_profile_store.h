#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_PROFILE_MAX 3
#define WIFI_SSID_MAX_LEN 32
#define WIFI_PASSWORD_MAX_LEN 64

typedef struct {
    char ssid[WIFI_SSID_MAX_LEN + 1];
    char password[WIFI_PASSWORD_MAX_LEN + 1];
    uint8_t priority;
    bool enabled;
} wifi_profile_t;

typedef struct {
    uint8_t count;
    wifi_profile_t profiles[WIFI_PROFILE_MAX];
} wifi_profiles_t;

/*
 * Build the connection order: enabled profiles only, ascending priority,
 * stable for equal priorities. Returns the number written to order (<= max).
 */
size_t wifiProfileSort(const wifi_profile_t *in, size_t count,
                       size_t *order, size_t max);
