#pragma once
// ESP-IDF's version macros, for the syntax checks only (arduino-esp32 3.x is on ESP-IDF 5.x).
#define ESP_IDF_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(5, 5, 0)
