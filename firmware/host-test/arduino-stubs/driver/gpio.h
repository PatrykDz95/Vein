#pragma once
// The ESP-IDF GPIO calls vein-runner uses, for the syntax checks only.
#include "esp_err_stub.h"
typedef int gpio_num_t;
esp_err_t gpio_pullup_en(gpio_num_t gpio_num);
