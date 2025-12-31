idf_component_register(
    SRCS "Gateway_IOT.c"
    INCLUDE_DIRS "."
    REQUIRES Ra_02 Firebase_database esp_wifi esp_event esp_netif nvs_flash esp_http_server freertos esp_system log
)
