#include "service_http.h"

#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

#include "battery_status.h"
#include "config_store.h"
#include "ota_update.h"
#include "wifi_manager.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

#define HTTP_BODY_MAX 4096
#define OTA_CHUNK 2048
#define OTA_CHECK_BYTES 512

static const char *TAG = "SERVICE_HTTP";
static drone_config_t *s_cfg;

static esp_err_t sendJson(httpd_req_t *req, cJSON *root)
{
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (out == NULL) {
        return httpd_resp_send_500(req);
    }

    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, out, strlen(out));
    free(out);
    return err;
}

static esp_err_t sendOk(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return sendJson(req, root);
}

static bool authorized(httpd_req_t *req)
{
    size_t len = httpd_req_get_hdr_value_len(req, "Authorization");
    if (len == 0 || len > 200) {
        return false;
    }

    char header[201] = {0};
    if (httpd_req_get_hdr_value_str(req, "Authorization", header,
                                    sizeof(header)) != ESP_OK) {
        return false;
    }
    if (strncmp(header, "Basic ", 6) != 0) {
        return false;
    }

    unsigned char decoded[160] = {0};
    size_t decoded_len = 0;
    int ret = mbedtls_base64_decode(decoded, sizeof(decoded), &decoded_len,
                                    (const unsigned char *)(header + 6),
                                    strlen(header + 6));
    if (ret != 0) {
        return false;
    }

    char expected[DRONE_AUTH_PASSWORD_MAX + 8] = {0};
    snprintf(expected, sizeof(expected), "admin:%s", s_cfg->auth_password);
    return decoded_len == strlen(expected) &&
           memcmp(decoded, expected, decoded_len) == 0;
}

static esp_err_t requireAuth(httpd_req_t *req)
{
    if (authorized(req)) {
        return ESP_OK;
    }
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"ESP-Drone\"");
    httpd_resp_send(req, "Authentication required", HTTPD_RESP_USE_STRLEN);
    return ESP_FAIL;
}

static int readBody(httpd_req_t *req, char *buffer, size_t max)
{
    const size_t len = req->content_len;
    if (len == 0 || len >= max) {
        return -1;
    }

    size_t received = 0;
    while (received < len) {
        int r = httpd_req_recv(req, buffer + received, len - received);
        if (r <= 0) {
            return -1;
        }
        received += (size_t)r;
    }
    buffer[len] = '\0';
    return (int)len;
}

static esp_err_t rootHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, index_html_start,
                           index_html_end - index_html_start);
}

static const char *wifiStateName(wifi_state_t state)
{
    switch (state) {
        case WIFI_STATE_CONNECTING: return "connecting";
        case WIFI_STATE_CONNECTED: return "connected";
        case WIFI_STATE_ERROR: return "error";
        default: return "off";
    }
}

static cJSON *batteryJson(void)
{
    battery_status_t battery;
    const bool valid = batteryStatusRead(&battery);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "valid", valid);
    if (valid) {
        cJSON_AddNumberToObject(root, "voltage_v", battery.voltage);
        cJSON_AddNumberToObject(root, "voltage_mv", battery.millivolts);
        cJSON_AddNumberToObject(root, "percent", battery.percent);
        cJSON_AddBoolToObject(root, "low", battery.low);
        cJSON_AddBoolToObject(root, "critical", battery.critical);
    }
    return root;
}

static esp_err_t batteryHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }
    return sendJson(req, batteryJson());
}

static esp_err_t statusHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "version", esp_app_get_description()->version);
    cJSON_AddNumberToObject(root, "free_heap", esp_get_free_heap_size());
    cJSON_AddStringToObject(root, "wifi_state", wifiStateName(wifiManagerGetState()));
    cJSON_AddItemToObject(root, "battery", batteryJson());
    cJSON_AddNumberToObject(root, "active_flight_slot", configStoreGetActiveSlot());

    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running != NULL) {
        cJSON_AddStringToObject(root, "running_partition", running->label);
        if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
            cJSON_AddNumberToObject(root, "slot", 0);
        } else if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) {
            cJSON_AddNumberToObject(root, "slot", 1);
        }
    }

    return sendJson(req, root);
}

static esp_err_t wifiHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }

    if (req->method == HTTP_GET) {
        wifi_profile_t profiles[WIFI_PROFILE_MAX] = {0};
        const size_t count = wifiManagerGetProfiles(profiles, WIFI_PROFILE_MAX);
        cJSON *root = cJSON_CreateObject();
        cJSON *array = cJSON_CreateArray();
        for (size_t i = 0; i < WIFI_PROFILE_MAX; i++) {
            cJSON *item = cJSON_CreateObject();
            cJSON_AddStringToObject(item, "ssid",
                                    i < count ? profiles[i].ssid : "");
            cJSON_AddStringToObject(item, "password", "");
            cJSON_AddNumberToObject(item, "priority",
                                    i < count ? profiles[i].priority : i);
            cJSON_AddBoolToObject(item, "enabled",
                                  i < count ? profiles[i].enabled : false);
            cJSON_AddItemToArray(array, item);
        }
        cJSON_AddItemToObject(root, "profiles", array);
        return sendJson(req, root);
    }

    char body[HTTP_BODY_MAX];
    if (readBody(req, body, sizeof(body)) < 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
    }

    cJSON *array = cJSON_GetObjectItemCaseSensitive(root, "profiles");
    if (!cJSON_IsArray(array)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "profiles[] required");
    }

    wifi_profile_t existing[WIFI_PROFILE_MAX] = {0};
    const size_t existing_count = wifiManagerGetProfiles(existing, WIFI_PROFILE_MAX);
    wifi_profile_t next[WIFI_PROFILE_MAX] = {0};
    const int input_count = cJSON_GetArraySize(array);
    if (input_count > WIFI_PROFILE_MAX) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "max 3 profiles");
    }

    for (int i = 0; i < input_count; i++) {
        cJSON *item = cJSON_GetArrayItem(array, i);
        cJSON *ssid = cJSON_GetObjectItemCaseSensitive(item, "ssid");
        cJSON *password = cJSON_GetObjectItemCaseSensitive(item, "password");
        cJSON *priority = cJSON_GetObjectItemCaseSensitive(item, "priority");
        cJSON *enabled = cJSON_GetObjectItemCaseSensitive(item, "enabled");

        if (!cJSON_IsString(ssid) || !cJSON_IsBool(enabled)) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid profile");
        }
        if (strlen(ssid->valuestring) > WIFI_SSID_MAX_LEN) {
            cJSON_Delete(root);
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "ssid too long");
        }

        strlcpy(next[i].ssid, ssid->valuestring, sizeof(next[i].ssid));
        next[i].enabled = cJSON_IsTrue(enabled);
        next[i].priority = cJSON_IsNumber(priority)
                               ? (uint8_t)priority->valueint
                               : (uint8_t)i;

        if (cJSON_IsString(password) && password->valuestring[0] != '\0') {
            if (strlen(password->valuestring) > WIFI_PASSWORD_MAX_LEN) {
                cJSON_Delete(root);
                return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                           "password too long");
            }
            strlcpy(next[i].password, password->valuestring,
                    sizeof(next[i].password));
        } else {
            for (size_t j = 0; j < existing_count; j++) {
                if (strcmp(existing[j].ssid, next[i].ssid) == 0) {
                    strlcpy(next[i].password, existing[j].password,
                            sizeof(next[i].password));
                    break;
                }
            }
        }
    }

    cJSON_Delete(root);
    esp_err_t err = wifiManagerSetProfiles(next, WIFI_PROFILE_MAX);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "save failed");
    }
    return sendOk(req);
}

static void addFloatArray(cJSON *root, const char *name, const float values[3])
{
    cJSON *array = cJSON_CreateArray();
    for (int i = 0; i < 3; i++) {
        cJSON_AddItemToArray(array, cJSON_CreateNumber(values[i]));
    }
    cJSON_AddItemToObject(root, name, array);
}

static bool updateFloatArray(cJSON *root, const char *name, float values[3])
{
    cJSON *array = cJSON_GetObjectItemCaseSensitive(root, name);
    if (array == NULL) {
        return true;
    }
    if (!cJSON_IsArray(array) || cJSON_GetArraySize(array) != 3) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        cJSON *item = cJSON_GetArrayItem(array, i);
        if (!cJSON_IsNumber(item)) {
            return false;
        }
        values[i] = (float)item->valuedouble;
    }
    return true;
}

static bool updateFloat(cJSON *root, const char *name, float *value)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    if (item == NULL) {
        return true;
    }
    if (!cJSON_IsNumber(item)) {
        return false;
    }
    *value = (float)item->valuedouble;
    return true;
}

static esp_err_t configHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }

    if (req->method == HTTP_GET) {
        cJSON *root = cJSON_CreateObject();
        addFloatArray(root, "att_kp", s_cfg->att_kp);
        addFloatArray(root, "att_ki", s_cfg->att_ki);
        addFloatArray(root, "att_kd", s_cfg->att_kd);
        addFloatArray(root, "rate_kp", s_cfg->rate_kp);
        addFloatArray(root, "rate_ki", s_cfg->rate_ki);
        addFloatArray(root, "rate_kd", s_cfg->rate_kd);
        cJSON_AddNumberToObject(root, "trim_roll", s_cfg->trim_roll);
        cJSON_AddNumberToObject(root, "trim_pitch", s_cfg->trim_pitch);
        cJSON_AddNumberToObject(root, "max_angle", s_cfg->max_angle);
        cJSON_AddNumberToObject(root, "max_yaw_rate", s_cfg->max_yaw_rate);
        cJSON_AddNumberToObject(root, "max_thrust", s_cfg->max_thrust);
        cJSON_AddNumberToObject(root, "min_thrust", s_cfg->min_thrust);
        cJSON_AddNumberToObject(root, "x_mode", s_cfg->x_mode);
        cJSON_AddStringToObject(root, "auth_password", s_cfg->auth_password);
        return sendJson(req, root);
    }

    char body[HTTP_BODY_MAX];
    if (readBody(req, body, sizeof(body)) < 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
    }

    drone_config_t next = *s_cfg;
    bool ok = true;
    ok &= updateFloatArray(root, "att_kp", next.att_kp);
    ok &= updateFloatArray(root, "att_ki", next.att_ki);
    ok &= updateFloatArray(root, "att_kd", next.att_kd);
    ok &= updateFloatArray(root, "rate_kp", next.rate_kp);
    ok &= updateFloatArray(root, "rate_ki", next.rate_ki);
    ok &= updateFloatArray(root, "rate_kd", next.rate_kd);
    ok &= updateFloat(root, "trim_roll", &next.trim_roll);
    ok &= updateFloat(root, "trim_pitch", &next.trim_pitch);
    ok &= updateFloat(root, "max_angle", &next.max_angle);
    ok &= updateFloat(root, "max_yaw_rate", &next.max_yaw_rate);
    ok &= updateFloat(root, "max_thrust", &next.max_thrust);
    ok &= updateFloat(root, "min_thrust", &next.min_thrust);

    cJSON *x_mode = cJSON_GetObjectItemCaseSensitive(root, "x_mode");
    if (x_mode != NULL) {
        if (!cJSON_IsNumber(x_mode)) {
            ok = false;
        } else {
            next.x_mode = (uint8_t)x_mode->valueint;
        }
    }

    cJSON *password = cJSON_GetObjectItemCaseSensitive(root, "auth_password");
    if (password != NULL) {
        if (!cJSON_IsString(password) ||
            strlen(password->valuestring) == 0 ||
            strlen(password->valuestring) > DRONE_AUTH_PASSWORD_MAX) {
            ok = false;
        } else {
            strlcpy(next.auth_password, password->valuestring,
                    sizeof(next.auth_password));
        }
    }

    if (!ok) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid config");
    }

    esp_err_t err = configStoreSave(&next);
    cJSON_Delete(root);
    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "save rejected");
    }
    *s_cfg = next;
    return sendOk(req);
}

static esp_err_t otaError(httpd_req_t *req, httpd_err_code_t status,
                          const char *message)
{
    esp_err_t err = httpd_resp_send_err(req, status, message);
    wifiManagerPause(false);
    return err;
}

static esp_err_t otaHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }

    const size_t total = req->content_len;
    if (total == 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "empty image");
    }

    uint8_t *buffer = malloc(OTA_CHUNK);
    if (buffer == NULL) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "no memory");
    }

    wifiManagerPause(true);

    /* Read and validate the descriptor before esp_ota_begin() erases the
     * inactive slot. A rejected upload must not destroy the fallback image. */
    const size_t check_len = total < OTA_CHECK_BYTES ? total : OTA_CHECK_BYTES;
    size_t received = 0;
    while (received < check_len) {
        int r = httpd_req_recv(req, (char *)buffer + received,
                               check_len - received);
        if (r <= 0) {
            free(buffer);
            return otaError(req, HTTPD_400_BAD_REQUEST, "upload interrupted");
        }
        received += (size_t)r;
    }

    esp_err_t err = otaUpdateCheckImage(buffer, received);
    if (err != ESP_OK) {
        free(buffer);
        return otaError(req, HTTPD_400_BAD_REQUEST, "invalid image");
    }

    err = otaUpdateBegin(total);
    if (err != ESP_OK) {
        free(buffer);
        return otaError(req, HTTPD_400_BAD_REQUEST,
                        "OTA unavailable (pending image?)");
    }

    err = otaUpdateWrite(buffer, received);
    if (err != ESP_OK) {
        free(buffer);
        otaUpdateAbort();
        return otaError(req, HTTPD_400_BAD_REQUEST, "image rejected");
    }

    while (received < total) {
        int r = httpd_req_recv(req, (char *)buffer, OTA_CHUNK);
        if (r <= 0) {
            free(buffer);
            otaUpdateAbort();
            return otaError(req, HTTPD_400_BAD_REQUEST, "upload interrupted");
        }
        err = otaUpdateWrite(buffer, (size_t)r);
        if (err != ESP_OK) {
            free(buffer);
            otaUpdateAbort();
            return otaError(req, HTTPD_400_BAD_REQUEST, "image rejected");
        }
        received += (size_t)r;
    }
    free(buffer);

    err = otaUpdateEnd();
    if (err != ESP_OK) {
        return otaError(req, HTTPD_400_BAD_REQUEST, "OTA finish failed");
    }

    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

static esp_err_t rebootHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }
    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return ESP_OK;
}

static esp_err_t bootHandler(httpd_req_t *req)
{
    if (requireAuth(req) != ESP_OK) {
        return ESP_FAIL;
    }

    char body[256];
    if (readBody(req, body, sizeof(body)) < 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad body");
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad json");
    }
    cJSON *slot = cJSON_GetObjectItemCaseSensitive(root, "slot");
    if (!cJSON_IsNumber(slot) || (slot->valueint != 0 && slot->valueint != 1)) {
        cJSON_Delete(root);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "slot 0/1 required");
    }

    const esp_partition_subtype_t subtype =
        slot->valueint == 0 ? ESP_PARTITION_SUBTYPE_APP_OTA_0
                            : ESP_PARTITION_SUBTYPE_APP_OTA_1;
    cJSON_Delete(root);
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, subtype, NULL);
    if (partition == NULL) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "partition not found");
    }
    if (esp_ota_set_boot_partition(partition) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "set boot failed");
    }
    sendOk(req);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
    return ESP_OK;
}

static esp_err_t registerUri(httpd_handle_t server, const char *uri,
                             httpd_method_t method, esp_err_t (*handler)(httpd_req_t *))
{
    const httpd_uri_t entry = {
        .uri = uri,
        .method = method,
        .handler = handler,
        .user_ctx = NULL,
    };
    return httpd_register_uri_handler(server, &entry);
}

esp_err_t serviceHttpStart(void)
{
    esp_err_t err = configStoreInit();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "config store init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_cfg = calloc(1, sizeof(*s_cfg));
    if (s_cfg == NULL) {
        return ESP_ERR_NO_MEM;
    }

    err = configStoreLoad(s_cfg);
    if (err == ESP_ERR_NOT_FOUND) {
        configStoreSave(s_cfg);
    } else if (err != ESP_OK) {
        ESP_LOGW(TAG, "config load failed, using defaults");
        configStoreDefaults(s_cfg);
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    /* cJSON float printing (sprintf/_dtoa_r) needs a deep stack. */
    config.stack_size = 16384;
    config.lru_purge_enable = true;
    config.max_open_sockets = 4;
    config.max_uri_handlers = 12;

    httpd_handle_t server = NULL;
    err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    const struct {
        const char *uri;
        httpd_method_t method;
        esp_err_t (*handler)(httpd_req_t *);
    } routes[] = {
        {"/", HTTP_GET, rootHandler},
        {"/api/status", HTTP_GET, statusHandler},
        {"/api/battery", HTTP_GET, batteryHandler},
        {"/api/wifi", HTTP_GET, wifiHandler},
        {"/api/wifi", HTTP_POST, wifiHandler},
        {"/api/config", HTTP_GET, configHandler},
        {"/api/config", HTTP_POST, configHandler},
        {"/api/ota", HTTP_POST, otaHandler},
        {"/api/reboot", HTTP_POST, rebootHandler},
        {"/api/boot", HTTP_POST, bootHandler},
    };

    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        err = registerUri(server, routes[i].uri, routes[i].method, routes[i].handler);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "register %s failed: %s", routes[i].uri,
                     esp_err_to_name(err));
            return err;
        }
    }

    ESP_LOGI(TAG, "HTTP service started (auth: admin)");
    return ESP_OK;
}
