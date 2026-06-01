#ifndef ESP_NOW_RECEIVER_H
#define ESP_NOW_RECEIVER_H

#include "esp_err.h"

/**
 * @brief Initialize NVS, WiFi, and ESP-NOW
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t esp_now_receiver_init(void);

#endif // ESP_NOW_RECEIVER_H
