#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

// LoRa SX1278 pin mapping for ESP32
#define LORA_RST   14
#define LORA_DIO0   9
#define LORA_MOSI  11
#define LORA_MISO  13
#define LORA_SCK   12
#define LORA_CS    10

#define LoRa_SX1278_PIN_SCK GPIO_NUM_12    // SPI SCK
#define LoRa_SX1278_PIN_MISO GPIO_NUM_13   // SPI MISO
#define LoRa_SX1278_PIN_MOSI GPIO_NUM_11   // SPI MOSI
#define LoRa_SX1278_PIN_CS GPIO_NUM_10     // SPI CS
#define LoRa_SX1278_PIN_RESET GPIO_NUM_14  // LoRa Reset
#define LoRa_SX1278_PIN_DIO0 GPIO_NUM_9   // LoRa DIO0 interrupt

esp_err_t lora_init(void);
int lora_receive(uint8_t *buffer, size_t size);
