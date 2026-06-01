#ifndef AHT21_DRIVER_H
#define AHT21_DRIVER_H

#include "esp_err.h"
#include "driver/i2c_master.h"

esp_err_t aht21_init(i2c_master_bus_handle_t bus_handle);
esp_err_t aht21_read_data(float *temp, float *hum);

#endif // AHT21_DRIVER_H