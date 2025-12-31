#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

void firebase_init(void);
esp_err_t firebase_send_json(const char* path, const char* json_data);
