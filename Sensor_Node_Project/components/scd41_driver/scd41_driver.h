#ifndef SCD41_DRIVER_H
#define SCD41_DRIVER_H

#include "esp_err.h"
#include <stdint.h>
#include "driver/i2c_master.h"

esp_err_t scd41_init(i2c_master_bus_handle_t bus_handle);
esp_err_t scd41_read_data(uint16_t *co2);

#endif // SCD41_DRIVER_H