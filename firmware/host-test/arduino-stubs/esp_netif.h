#pragma once
typedef int esp_err_t;
#define ESP_OK 0
esp_err_t esp_netif_tcpip_exec(esp_err_t (*fn)(void* ctx), void* ctx);
