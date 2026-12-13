#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "wifi_profile_store.h"

typedef enum {
    WIFI_STATE_OFF = 0,
    WIFI_STATE_CONNECTING,
    WIFI_STATE_CONNECTED,
    WIFI_STATE_ERROR,
} wifi_state_t;

typedef bool (*wifi_manager_flight_active_fn)(void);

esp_err_t wifiManagerInit(void);
esp_err_t wifiManagerStart(void);
wifi_state_t wifiManagerGetState(void);
esp_err_t wifiManagerSetProfiles(const wifi_profile_t *profiles, size_t count);
size_t wifiManagerGetProfiles(wifi_profile_t *out, size_t max);

/* Avoid scans/associations while the flight controller is armed. The callback
 * is optional; Service mode leaves it unset. */
void wifiManagerSetFlightActiveCallback(wifi_manager_flight_active_fn cb);

/* Temporarily stop scanning/connecting, e.g. during an OTA upload. */
void wifiManagerPause(bool pause);
