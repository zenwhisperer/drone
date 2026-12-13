#include "service_http.h"

#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "SERVICE_HTTP";

static esp_err_t rootHandler(httpd_req_t *req)
{
    static const char page[] =
        "<!doctype html><html><body>"
        "<h1>ESP-Drone Service Mode</h1>"
        "<p>Web backend and OTA are implemented in the next task.</p>"
        "</body></html>";
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
}

esp_err_t serviceHttpStart(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 4096;
    config.lru_purge_enable = true;
    config.max_open_sockets = 4;

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    const httpd_uri_t root = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = rootHandler,
        .user_ctx = NULL,
    };
    err = httpd_register_uri_handler(server, &root);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "register / failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "HTTP service started");
    return ESP_OK;
}
