#include "firebase_db.h"
#include "firebase_config.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include <string.h>

static const char *TAG = "FIREBASE";

void firebase_init(void) {
    // Nếu cần khởi tạo gì cho Firebase thì để ở đây
}

esp_err_t firebase_send_json(const char* path, const char* json_data) {
    char url[256];
    snprintf(url, sizeof(url), "%s/%s.json?auth=%s", FIREBASE_HOST, path, FIREBASE_SECRET);
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_PUT,
        .timeout_ms = 5000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json_data, strlen(json_data));
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Data sent to Firebase: %s", json_data);
    } else {
        ESP_LOGE(TAG, "Failed to send data: %s", esp_err_to_name(err));
    }
    esp_http_client_cleanup(client);
    return err;
}
