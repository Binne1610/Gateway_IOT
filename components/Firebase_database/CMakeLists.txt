idf_component_register(
    SRCS "firebase_db.c"
    INCLUDE_DIRS "."
    REQUIRES esp_http_client esp-tls mbedtls
)
