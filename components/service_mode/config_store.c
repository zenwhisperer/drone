#include "config_store.h"

#include <math.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pid.h"

#define CONFIG_PARTITION "wifi_cfg"
#define CONFIG_NAMESPACE "config"
#define CONFIG_KEY "cfg"
#define ACTIVE_SLOT_KEY "active_slot"

static const char *TAG = "CONFIG_STORE";
static nvs_handle_t s_nvs;
static bool s_nvs_open;

static bool finiteInRange(float value, float min, float max)
{
    return isfinite(value) && value >= min && value <= max;
}

static bool configValid(const drone_config_t *cfg)
{
    if (cfg->magic != DRONE_CONFIG_MAGIC ||
        cfg->version != DRONE_CONFIG_VERSION) {
        return false;
    }

    for (int i = 0; i < 3; i++) {
        if (!finiteInRange(cfg->att_kp[i], 0, 1000) ||
            !finiteInRange(cfg->att_ki[i], 0, 1000) ||
            !finiteInRange(cfg->att_kd[i], 0, 1000) ||
            !finiteInRange(cfg->rate_kp[i], 0, 5000) ||
            !finiteInRange(cfg->rate_ki[i], 0, 5000) ||
            !finiteInRange(cfg->rate_kd[i], 0, 1000)) {
            return false;
        }
    }

    if (!finiteInRange(cfg->trim_roll, -20, 20) ||
        !finiteInRange(cfg->trim_pitch, -20, 20) ||
        !finiteInRange(cfg->max_angle, 0, 45) ||
        !finiteInRange(cfg->max_yaw_rate, 0, 360) ||
        !finiteInRange(cfg->max_thrust, 0, 60000) ||
        !finiteInRange(cfg->min_thrust, 0, cfg->max_thrust) ||
        (cfg->x_mode != 0 && cfg->x_mode != 1)) {
        return false;
    }

    if (cfg->auth_password[0] == '\0') {
        return false;
    }

    return true;
}

void configStoreDefaults(drone_config_t *out)
{
    memset(out, 0, sizeof(*out));
    out->magic = DRONE_CONFIG_MAGIC;
    out->version = DRONE_CONFIG_VERSION;

    out->att_kp[0] = PID_ROLL_KP;
    out->att_ki[0] = PID_ROLL_KI;
    out->att_kd[0] = PID_ROLL_KD;
    out->att_kp[1] = PID_PITCH_KP;
    out->att_ki[1] = PID_PITCH_KI;
    out->att_kd[1] = PID_PITCH_KD;
    out->att_kp[2] = PID_YAW_KP;
    out->att_ki[2] = PID_YAW_KI;
    out->att_kd[2] = PID_YAW_KD;

    out->rate_kp[0] = PID_ROLL_RATE_KP;
    out->rate_ki[0] = PID_ROLL_RATE_KI;
    out->rate_kd[0] = PID_ROLL_RATE_KD;
    out->rate_kp[1] = PID_PITCH_RATE_KP;
    out->rate_ki[1] = PID_PITCH_RATE_KI;
    out->rate_kd[1] = PID_PITCH_RATE_KD;
    out->rate_kp[2] = PID_YAW_RATE_KP;
    out->rate_ki[2] = PID_YAW_RATE_KI;
    out->rate_kd[2] = PID_YAW_RATE_KD;

    out->trim_roll = 0.0f;
    out->trim_pitch = 0.0f;
    out->max_angle = 30.0f;
    out->max_yaw_rate = 90.0f;
    out->max_thrust = 60000.0f;
    out->min_thrust = 1000.0f;
    out->x_mode = 1;
    strlcpy(out->auth_password, "espdrone", sizeof(out->auth_password));
}

esp_err_t configStoreInit(void)
{
    if (s_nvs_open) {
        return ESP_OK;
    }

    esp_err_t err = nvs_flash_init_partition(CONFIG_PARTITION);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase_partition(CONFIG_PARTITION));
        err = nvs_flash_init_partition(CONFIG_PARTITION);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "partition init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = nvs_open_from_partition(CONFIG_PARTITION, CONFIG_NAMESPACE,
                                  NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "namespace open failed: %s", esp_err_to_name(err));
        return err;
    }
    s_nvs_open = true;
    return ESP_OK;
}

esp_err_t configStoreLoad(drone_config_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_nvs_open) {
        esp_err_t err = configStoreInit();
        if (err != ESP_OK) {
            return err;
        }
    }

    size_t length = sizeof(*out);
    esp_err_t err = nvs_get_blob(s_nvs, CONFIG_KEY, out, &length);
    if (err != ESP_OK || length != sizeof(*out) || !configValid(out)) {
        configStoreDefaults(out);
        return ESP_ERR_NOT_FOUND;
    }
    return ESP_OK;
}

esp_err_t configStoreSave(const drone_config_t *in)
{
    if (in == NULL || !configValid(in) || !s_nvs_open) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = nvs_set_blob(s_nvs, CONFIG_KEY, in, sizeof(*in));
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    return err;
}

int configStoreGetActiveSlot(void)
{
    if (!s_nvs_open) {
        return -1;
    }
    uint8_t slot = 0;
    if (nvs_get_u8(s_nvs, ACTIVE_SLOT_KEY, &slot) != ESP_OK || slot > 1) {
        return -1;
    }
    return slot;
}

esp_err_t configStoreSetActiveSlot(uint8_t slot)
{
    if (!s_nvs_open || slot > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = nvs_set_u8(s_nvs, ACTIVE_SLOT_KEY, slot);
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    return err;
}
