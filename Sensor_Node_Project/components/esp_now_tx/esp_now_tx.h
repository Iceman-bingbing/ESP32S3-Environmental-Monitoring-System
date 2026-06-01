#ifndef ESP_NOW_TX_H
#define ESP_NOW_TX_H

#include "esp_err.h"
#include "common_structs.h"

esp_err_t esp_now_tx_init(void);
esp_err_t esp_now_send_sensor_data(sensor_data_t *data);

#endif // ESP_NOW_TX_H