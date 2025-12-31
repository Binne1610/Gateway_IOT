idf_component_register(
    SRCS "lora_sx1278.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_spi esp_driver_gpio freertos log
)
