
#include "firebase_db.h"
#include "firebase_config.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include <string.h>
#include <time.h>

static const char *TAG = "FIREBASE";

void firebase_init(void) {
    // Nếu cần khởi tạo gì cho Firebase thì để ở đây
}

esp_err_t firebase_send_json(const char* path, const char* json_data) {
    // Tạo đường dẫn với timestamp để lưu từng bản ghi riêng biệt
    time_t now = time(NULL);
    char url[256];
    snprintf(url, sizeof(url), "https://%s/%s/%lld.json?auth=%s", 
             FIREBASE_HOST, path, now, FIREBASE_SECRET);
    
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_PUT,
        .timeout_ms = 5000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, json_data, strlen(json_data));
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        int status_code = esp_http_client_get_status_code(client);
        if (status_code == 200 || status_code == 201 || status_code == 204) {
            ESP_LOGI(TAG, "SUCCESS: Data sent to Firebase (Status: %d)", status_code);
            ESP_LOGI(TAG, "Payload: %s", json_data);
        } else {
            ESP_LOGW(TAG, "WARNING: Sent but Firebase returned status: %d", status_code);
        }
    } else {
        ESP_LOGE(TAG, "ERROR: Failed to connect to Firebase: %s", esp_err_to_name(err));
    }
    esp_http_client_cleanup(client);
    return err;
}
