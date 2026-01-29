#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <time.h>
#include <sys/time.h>
#include "esp_log.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_http_server.h"
#include "esp_sntp.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "lora_sx1278.h"
#include "firebase_db.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[]   asm("_binary_index_html_end");
extern const char style_css_start[]  asm("_binary_style_css_start");
extern const char style_css_end[]    asm("_binary_style_css_end");
extern const char main_js_start[]    asm("_binary_main_js_start");
extern const char main_js_end[]      asm("_binary_main_js_end");
extern const char favicon_ico_start[] asm("_binary_favicon_ico_start");
extern const char favicon_ico_end[]   asm("_binary_favicon_ico_end");

#define AP_SSID     "BK_IOT_26"
#define AP_PASSWORD "Bkiot@2024"

static const char *TAG = "AP_WEB";

/* FIFO Queue cho dữ liệu sensor */
#define QUEUE_SIZE 50
typedef struct {
    char data[256];
    int len;
} sensor_data_t;

static QueueHandle_t sensor_queue = NULL;

#define NVS_NS   "config"
#define KEY_SSID "wifi_ssid"
#define KEY_PASS "wifi_pass"

static EventGroupHandle_t wifi_event_group;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
static int retry_count = 0;

static bool sta_connected = false;
static char connected_ssid[33] = "";

/* Trạng thái kết nối mới để polling */
static volatile char wifi_last_result[24] = "IDLE";

/* ------------------ NVS helpers ------------------ */
static char *nvs_get_string(const char *key)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NS, NVS_READONLY, &nvs) != ESP_OK)
        return NULL;
    size_t required = 0;
    if (nvs_get_str(nvs, key, NULL, &required) != ESP_OK) {
        nvs_close(nvs);
        return NULL;
    }
    char *buf = malloc(required);
    if (!buf) { nvs_close(nvs); return NULL; }
    if (nvs_get_str(nvs, key, buf, &required) != ESP_OK) {
        free(buf); buf=NULL;
    }
    nvs_close(nvs);
    return buf;
}

static void nvs_set_str_value(const char *key, const char *value)
{
    nvs_handle_t nvs;
    ESP_ERROR_CHECK(nvs_open(NVS_NS, NVS_READWRITE, &nvs));
    if (value && *value) ESP_ERROR_CHECK(nvs_set_str(nvs, key, value));
    else ESP_ERROR_CHECK(nvs_erase_key(nvs, key));
    ESP_ERROR_CHECK(nvs_commit(nvs));
    nvs_close(nvs);
}

/* ------------------ URL decode ------------------ */
static void url_decode(char *dst, const char *src)
{
    char a,b;
    while (*src) {
        if (*src=='%' && (a=src[1]) && (b=src[2]) && isxdigit(a) && isxdigit(b)) {
            if (a>='a') a -= 'a'-'A';
            if (a>='A') a = a-'A'+10; else a -= '0';
            if (b>='a') b -= 'a'-'A';
            if (b>='A') b = b-'A'+10; else b -= '0';
            *dst++ = 16*a + b;
            src += 3;
        } else if (*src=='+') {
            *dst++=' '; src++;
        } else {
            *dst++=*src++;
        }
    }
    *dst=0;
}

/* ------------------ form parser ------------------ */
typedef struct { char *key; char *value; } kv_t;

static int parse_form(const char *body, kv_t *out, int max_pairs)
{
    char *tmp = strdup(body);
    if(!tmp) return 0;
    int count = 0;
    char *token = strtok(tmp,"&");
    while (token && count < max_pairs) {
        char *eq = strchr(token,'=');
        if (eq) {
            *eq = 0;
            char *k = token;
            char *v = eq+1;
            out[count].key   = malloc(strlen(k)+1);
            out[count].value = malloc(strlen(v)+1);
            if(out[count].key && out[count].value){
                url_decode(out[count].key, k);
                url_decode(out[count].value, v);
                count++;
            }
        }
        token = strtok(NULL,"&");
    }
    free(tmp);
    return count;
}

/* ------------------ read POST body ------------------ */
static char *get_post_body(httpd_req_t *req)
{
    int total = req->content_len;
    if (total <= 0) return NULL;
    char *buf = malloc(total+1);
    if(!buf) return NULL;
    int got = 0;
    while (got < total) {
        int r = httpd_req_recv(req, buf+got, total-got);
        if (r <= 0) { free(buf); return NULL; }
        got += r;
    }
    buf[total]=0;
    return buf;
}

/* ------------------ static file handlers ------------------ */
static esp_err_t favicon_handler(httpd_req_t *req){
    httpd_resp_set_type(req,"image/x-icon");
    httpd_resp_send(req,favicon_ico_start,favicon_ico_end - favicon_ico_start);
    return ESP_OK;
}
static esp_err_t apple_touch_handler(httpd_req_t *req){
    httpd_resp_set_type(req,"image/png");
        httpd_resp_sendstr(req, ""); // Sending an empty response as the variables are removed
    return ESP_OK;
}
static esp_err_t js_handler(httpd_req_t *req){
    httpd_resp_set_type(req,"application/javascript");
    httpd_resp_send(req, main_js_start, main_js_end - main_js_start);
    return ESP_OK;
}
static esp_err_t css_handler(httpd_req_t *req){
    httpd_resp_set_type(req,"text/css");
    httpd_resp_send(req, style_css_start, style_css_end - style_css_start);
    return ESP_OK;
}

/* ------------------ HTML template replace ------------------ */
static void html_replace_send(httpd_req_t *req)
{
    size_t len = index_html_end - index_html_start;
    char *html = malloc(len+1);
    if(!html){ httpd_resp_sendstr(req,"MEM ERR"); return; }
    memcpy(html, index_html_start, len);
    html[len]=0;

    char wifi_status[64];
    if (sta_connected)
        snprintf(wifi_status,sizeof(wifi_status),"Đã kết nối: %s", connected_ssid);
    else
        strcpy(wifi_status,"Chưa có");

    char *pos;
    while ((pos = strstr(html, "%WIFI_CURRENT%"))) {
        size_t before = pos - html;
        size_t tag_len = 14;
        size_t val_len = strlen(wifi_status);
        char *newbuf = malloc(strlen(html) + val_len + 8);
        if(!newbuf) break;
        strncpy(newbuf, html, before);
        strcpy(newbuf + before, wifi_status);
        strcpy(newbuf + before + val_len, pos + tag_len);
        free(html);
        html = newbuf;
    }

    httpd_resp_set_type(req,"text/html");
    httpd_resp_send(req, html, strlen(html));
    free(html);
}
static esp_err_t root_handler(httpd_req_t *req){ html_replace_send(req); return ESP_OK; }

/* ------------------ WiFi scan (JSON) ------------------ */
static esp_err_t scan_handler(httpd_req_t *req)
{
    wifi_scan_config_t sc = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = true,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = { .min = 100, .max = 300 }
    };
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG,"Scan start failed: %s", esp_err_to_name(err));
        httpd_resp_set_type(req,"application/json");
        httpd_resp_sendstr(req,"[]");
        return ESP_OK;
    }
    uint16_t ap_num = 0;
    ESP_ERROR_CHECK(esp_wifi_scan_get_ap_num(&ap_num));
    wifi_ap_record_t *list = NULL;
    if (ap_num) {
        list = calloc(ap_num, sizeof(wifi_ap_record_t));
        if (list) ESP_ERROR_CHECK(esp_wifi_scan_get_ap_records(&ap_num, list));
    }

    httpd_resp_set_type(req,"application/json");
    httpd_resp_sendstr_chunk(req,"[");
    for(int i=0;i<ap_num;i++){
        char ssid[33];
        strncpy(ssid,(char*)list[i].ssid,32); ssid[32]=0;
        const char *auth = (list[i].authmode == WIFI_AUTH_OPEN) ? "OPEN" : "SECURED";
        char buf[256];
        snprintf(buf,sizeof(buf),
                 "%s{\"ssid\":\"%s\",\"rssi\":%d,\"auth\":\"%s\"}",
                 i?"," :"", ssid, list[i].rssi, auth);
        httpd_resp_sendstr_chunk(req, buf);
    }
    httpd_resp_sendstr_chunk(req,"]");
    httpd_resp_sendstr_chunk(req,NULL);
    free(list);
    return ESP_OK;
}

/* ------------------ WiFi event handler ------------------ */
static void wifi_sta_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *disc = (wifi_event_sta_disconnected_t*)data;
        ESP_LOGW(TAG,"STA disconnected reason=%d", disc->reason);
        sta_connected = false;
        connected_ssid[0]=0;

        bool auth_error =
            disc->reason == WIFI_REASON_AUTH_FAIL ||
            disc->reason == WIFI_REASON_HANDSHAKE_TIMEOUT ||
            disc->reason == WIFI_REASON_ASSOC_FAIL ||
            disc->reason == WIFI_REASON_MIC_FAILURE;

        if (retry_count < 4 && !auth_error) {
            retry_count++;
            ESP_LOGI(TAG,"Retry WiFi (%d/4)", retry_count);
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(wifi_event_group, WIFI_FAIL_BIT);
            if (auth_error) {
                strcpy((char*)wifi_last_result,"WRONG_PASSWORD");
            } else if (disc->reason == WIFI_REASON_NO_AP_FOUND) {
                strcpy((char*)wifi_last_result,"NO_AP");
            } else {
                strcpy((char*)wifi_last_result,"FAIL");
            }
            ESP_LOGE(TAG,"Final fail reason=%d -> %s", disc->reason, wifi_last_result);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t*)data;
        ESP_LOGI(TAG,"Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        sta_connected = true;
        wifi_config_t cfg;
        if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK) {
            strncpy(connected_ssid,(char*)cfg.sta.ssid,sizeof(connected_ssid)-1);
            // Lưu WiFi vào NVS để tự động kết nối lần sau
            nvs_set_str_value(KEY_SSID, (char*)cfg.sta.ssid);
            nvs_set_str_value(KEY_PASS, (char*)cfg.sta.password);
            ESP_LOGI(TAG, "Saved WiFi credentials to NVS");
        }
        ESP_LOGI(TAG, "WiFi connected successfully to SSID: %s", connected_ssid);
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
        strcpy((char*)wifi_last_result,"CONNECTED");
        
        // Khởi tạo SNTP để đồng bộ thời gian từ Internet
        ESP_LOGI(TAG, "Initializing SNTP for time sync...");
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "pool.ntp.org");
        esp_sntp_init();
        
        // Đặt timezone cho Việt Nam (UTC+7)
        setenv("TZ", "UTC-7", 1);
        tzset();
    }
}

/* ------------------ Poll status handler ------------------ */
static esp_err_t wifi_status_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req,"text/plain");
    httpd_resp_sendstr(req, (const char*)wifi_last_result);
    return ESP_OK;
}

/* ------------------ async wait task ------------------ */
static void wifi_connect_task(void *param)
{
    EventBits_t bits = xEventGroupWaitBits(
        wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE,
        pdMS_TO_TICKS(30000)
    );

    if (bits & WIFI_CONNECTED_BIT) {
        strcpy((char*)wifi_last_result,"CONNECTED");
    } else if (bits & WIFI_FAIL_BIT) {
        // Giữ nguyên FAIL hay WRONG_PASSWORD đã set ở handler
        if (strcmp((const char*)wifi_last_result,"WRONG_PASSWORD")!=0 &&
            strcmp((const char*)wifi_last_result,"FAIL")!=0)
            strcpy((char*)wifi_last_result,"FAIL");
    } else {
        strcpy((char*)wifi_last_result,"TIMEOUT");
    }
    vTaskDelete(NULL);
}

/* ------------------ /wifi_connect POST ------------------ */
static esp_err_t wifi_connect_post(httpd_req_t *req)
{
    char *body = get_post_body(req);
    if (!body) { httpd_resp_sendstr(req,"SSID_MISSING"); return ESP_OK; }

    kv_t kvs[10];
    int n = parse_form(body, kvs, 10);
    char *ssid=NULL,*pass=NULL;
    for (int i=0;i<n;i++){
        if (!strcmp(kvs[i].key,"ssid")) ssid = kvs[i].value;
        if (!strcmp(kvs[i].key,"password")) pass = kvs[i].value;
    }
    if (!ssid || !*ssid) {
        httpd_resp_sendstr(req,"SSID_MISSING");
        goto cleanup;
    }

    ESP_LOGI(TAG,"Connect request SSID=%s PASS_LEN=%d", ssid, pass? (int)strlen(pass):0);

    static bool sta_netif_created = false;
    if (!sta_netif_created) {
        // ĐÃ tạo trong start_apsta(); bỏ tạo lại để tránh trùng
        // esp_netif_create_default_wifi_sta();
        sta_netif_created = true; 
    }

    wifi_config_t sta_cfg = {0};
    strncpy((char*)sta_cfg.sta.ssid, ssid, sizeof(sta_cfg.sta.ssid)-1);
    if (pass) strncpy((char*)sta_cfg.sta.password, pass, sizeof(sta_cfg.sta.password)-1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));

    if (!wifi_event_group)
        wifi_event_group = xEventGroupCreate();

    esp_event_handler_instance_t h1,h2;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_sta_event, NULL, &h1);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_sta_event, NULL, &h2);

    retry_count = 0;
    sta_connected = false;
    connected_ssid[0]=0;
    xEventGroupClearBits(wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    strcpy((char*)wifi_last_result,"CONNECTING");

    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_wifi_connect();

    xTaskCreate(wifi_connect_task, "wifi_conn_wait", 4096, NULL, 5, NULL);

    httpd_resp_sendstr(req,"CONNECTING");

cleanup:
    free(body);
    for (int i=0;i<n;i++){ free(kvs[i].key); free(kvs[i].value); }
    return ESP_OK;
}

/* ------------------ Webserver init ------------------ */
static httpd_handle_t start_webserver(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.max_uri_handlers = 14;

    httpd_handle_t srv = NULL;
    if (httpd_start(&srv, &cfg) != ESP_OK) {
        ESP_LOGE(TAG,"HTTP start failed");
        return NULL;
    }

    httpd_uri_t uri_root   = { .uri="/", .method=HTTP_GET,  .handler=root_handler };
    httpd_uri_t uri_css    = { .uri="/style.css", .method=HTTP_GET, .handler=css_handler };
    httpd_uri_t uri_js     = { .uri="/main.js", .method=HTTP_GET, .handler=js_handler };
    httpd_uri_t uri_scan   = { .uri="/scan", .method=HTTP_GET, .handler=scan_handler };
    httpd_uri_t uri_wifi   = { .uri="/wifi_connect", .method=HTTP_POST, .handler=wifi_connect_post };
    httpd_uri_t uri_status = { .uri="/wifi_status", .method=HTTP_GET, .handler=wifi_status_handler };
    httpd_uri_t uri_fav    = { .uri="/favicon.ico", .method=HTTP_GET, .handler=favicon_handler };
    httpd_uri_t uri_app    = { .uri="/apple-touch-icon.png", .method=HTTP_GET, .handler=apple_touch_handler };
    httpd_uri_t uri_app2   = { .uri="/apple-touch-icon-precomposed.png", .method=HTTP_GET, .handler=apple_touch_handler };

    httpd_register_uri_handler(srv, &uri_root);
    httpd_register_uri_handler(srv, &uri_css);
    httpd_register_uri_handler(srv, &uri_js);
    httpd_register_uri_handler(srv, &uri_scan);
    httpd_register_uri_handler(srv, &uri_wifi);
    httpd_register_uri_handler(srv, &uri_status);
    httpd_register_uri_handler(srv, &uri_fav);
    httpd_register_uri_handler(srv, &uri_app);
    httpd_register_uri_handler(srv, &uri_app2);

    ESP_LOGI(TAG,"HTTP server started");
    return srv;
}

/* ------------------ Auto connect saved WiFi ------------------ */
static void auto_connect_saved_wifi(void)
{
    char *saved_ssid = nvs_get_string(KEY_SSID);
    char *saved_pass = nvs_get_string(KEY_PASS);
    
    if (saved_ssid && strlen(saved_ssid) > 0) {
        ESP_LOGI(TAG, "Found saved WiFi: %s, attempting auto-connect...", saved_ssid);
        
        wifi_config_t sta_cfg = {0};
        strncpy((char*)sta_cfg.sta.ssid, saved_ssid, sizeof(sta_cfg.sta.ssid)-1);
        if (saved_pass) {
            strncpy((char*)sta_cfg.sta.password, saved_pass, sizeof(sta_cfg.sta.password)-1);
        }
        
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_STA, &sta_cfg);
        
        if (!wifi_event_group)
            wifi_event_group = xEventGroupCreate();
        
        esp_event_handler_instance_t h1, h2;
        esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_sta_event, NULL, &h1);
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_sta_event, NULL, &h2);
        
        esp_wifi_connect();
    } else {
        ESP_LOGI(TAG, "No saved WiFi credentials found");
    }
    
    if (saved_ssid) free(saved_ssid);
    if (saved_pass) free(saved_pass);
}

/* ------------------ Start AP+STA ------------------ */
static void start_apsta(void)
{
    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    wifi_config_t apcfg = {0};
    strcpy((char*)apcfg.ap.ssid, AP_SSID);
    strcpy((char*)apcfg.ap.password, AP_PASSWORD);
    apcfg.ap.ssid_len       = strlen(AP_SSID);
    apcfg.ap.max_connection = 4;
    apcfg.ap.authmode       = (strlen(AP_PASSWORD) ? WIFI_AUTH_WPA_WPA2_PSK : WIFI_AUTH_OPEN);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &apcfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG,"APSTA started (AP SSID: %s)", AP_SSID);
    
    // Tự động kết nối WiFi đã lưu (nếu có)
    auto_connect_saved_wifi();
}

/* ------------------ Convert sensor data to JSON ------------------ */
static void convert_to_json(const char *raw_data, char *json_out, size_t json_size) {
    // Multi-Stage Sensor Reading support:
    // Input type:P - Partial (pH only): "type:P;pH:7.2;time:2026-01-16T14:30:25;boot:12;cycle:3"
    // Input type:F - Full: "type:F;pH:7.2;T:25.3;RH:65.0;EC:1.2;N:50;P:30;K:40;SW_T:28.5;SW_RH:70.2;time:2026-01-16T14:30:25;boot:12;cycle:6"
    // Output: {"type":"P","pH":7.2,"timestamp":"2026-01-16 14:30:25","boot":12,"cycle":3,"gateway_time":"2026-01-16 14:35:00"}
    
    char *out = json_out;
    out += snprintf(out, json_size - (out - json_out), "{");
    
    char *data_copy = strdup(raw_data);
    if (!data_copy) {
        snprintf(json_out, json_size, "{}");
        return;
    }
    
    char *token = strtok(data_copy, ";");
    bool first = true;
    
    while (token != NULL) {
        char *colon = strchr(token, ':');
        if (colon) {
            *colon = '\0';
            char *key = token;
            char *value = colon + 1;
            
            if (!first) {
                out += snprintf(out, json_size - (out - json_out), ",");
            }
            
            // Xử lý các trường đặc biệt
            if (strcmp(key, "type") == 0) {
                // type là string "P" hoặc "F"
                out += snprintf(out, json_size - (out - json_out), "\"type\":\"%s\"", value);
            } else if (strcmp(key, "time") == 0) {
                // time từ Node (ISO 8601) -> chuyển key thành "node_timestamp"
                out += snprintf(out, json_size - (out - json_out), "\"node_timestamp\":\"%s\"", value);
            } else {
                // Số (pH, T, RH, EC, N, P, K, SW_T, SW_RH, boot, cycle)
                out += snprintf(out, json_size - (out - json_out), "\"%s\":%s", key, value);
            }
            first = false;
        }
        token = strtok(NULL, ";");
    }
    
    // Thêm gateway timestamp (thời điểm Gateway nhận được)
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    
    char timestamp[32];
    strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &timeinfo);
    
    if (!first) {
        out += snprintf(out, json_size - (out - json_out), ",");
    }
    out += snprintf(out, json_size - (out - json_out), "\"gateway_timestamp\":\"%s\"", timestamp);
    
    snprintf(out, json_size - (out - json_out), "}");
    free(data_copy);
}

/* ------------------ LoRa RX task ------------------ */
void lora_rx_task(void *pv) {
    uint8_t rx_buf[256];
    lora_init();
    ESP_LOGI("LORA", "LoRa RX task started");
    while (1) {
        int len = lora_receive(rx_buf, sizeof(rx_buf));
        if (len > 0) {
            rx_buf[len] = 0;
            ESP_LOGI("LORA", "Received: %s", rx_buf);
            
            // Push vào queue thay vì gửi trực tiếp
            sensor_data_t sensor_data;
            memcpy(sensor_data.data, rx_buf, len);
            sensor_data.data[len] = 0;
            sensor_data.len = len;
            
            if (xQueueSend(sensor_queue, &sensor_data, 0) != pdTRUE) {
                ESP_LOGW("LORA", "Queue full, data dropped!");
            } else {
                ESP_LOGI("LORA", "Data pushed to queue");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/* ------------------ Firebase upload task ------------------ */
void firebase_upload_task(void *pv) {
    firebase_init();
    ESP_LOGI("FIREBASE", "Firebase upload task started");
    
    sensor_data_t sensor_data;
    while (1) {
        // Chờ dữ liệu từ queue (block cho đến khi có data)
        if (xQueueReceive(sensor_queue, &sensor_data, portMAX_DELAY) == pdTRUE) {
            ESP_LOGI("FIREBASE", "Processing data from queue: %s", sensor_data.data);
            
            // Chuyển đổi sang JSON
            char json_data[512];
            convert_to_json(sensor_data.data, json_data, sizeof(json_data));
            ESP_LOGI("FIREBASE", "JSON: %s", json_data);
            
            // Gửi lên Firebase (có thể mất 1-2s, nhưng không block LoRa RX)
            firebase_send_json("gateway/data", json_data);
        }
    }
}

/* ------------------ main ------------------ */
void app_main(void)
{
    ESP_LOGI(TAG,"Starting WiFi Config Portal");
    esp_err_t nvret = nvs_flash_init();
    if (nvret == ESP_ERR_NVS_NO_FREE_PAGES || nvret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_log_level_set("httpd_uri", ESP_LOG_ERROR);
    esp_log_level_set("httpd_txrx", ESP_LOG_INFO);
    esp_log_level_set("httpd_parser", ESP_LOG_INFO);

    start_apsta();

    httpd_handle_t server = start_webserver();
    if (!server) {
        ESP_LOGE(TAG,"Webserver failed - restart");
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_restart();
    }

    // Tạo FIFO queue
    sensor_queue = xQueueCreate(QUEUE_SIZE, sizeof(sensor_data_t));
    if (sensor_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create queue!");
        esp_restart();
    }
    ESP_LOGI(TAG, "FIFO Queue created (size: %d)", QUEUE_SIZE);
    
    // Tạo LoRa RX task (priority 10 - cao)
    xTaskCreate(lora_rx_task, "lora_rx_task", 8192, NULL, 10, NULL);
    
    // Tạo Firebase upload task (priority 5 - thấp hơn)
    xTaskCreate(firebase_upload_task, "firebase_task", 8192, NULL, 5, NULL);

    ESP_LOGI(TAG,"=================================");
    ESP_LOGI(TAG,"Portal Ready");
    ESP_LOGI(TAG,"AP SSID: %s  PASS: %s", AP_SSID, AP_PASSWORD);
    ESP_LOGI(TAG,"Browse: http://192.168.4.1");
    ESP_LOGI(TAG,"=================================");
}