#include "aht21_driver.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#define I2C_MASTER_FREQ_HZ 100000
#define AHT21_SENSOR_ADDR 0x38

static const char *TAG = "aht21_driver";
static i2c_master_dev_handle_t aht21_handle;

esp_err_t aht21_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AHT21_SENSOR_ADDR,
        .scl_speed_hz = I2C_MASTER_FREQ_HZ,
    };

    esp_err_t err = i2c_master_bus_add_device(bus_handle, &dev_cfg, &aht21_handle);
    if (err != ESP_OK) return err;

    vTaskDelay(pdMS_TO_TICKS(40)); // Wait for AHT21 power on

    uint8_t init_cmd[3] = {0xBE, 0x08, 0x00};
    err = i2c_master_transmit(aht21_handle, init_cmd, sizeof(init_cmd), 1000);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(10));

    ESP_LOGI(TAG, "AHT21 initialized");
    return ESP_OK;
}

esp_err_t aht21_read_data(float *temp, float *hum)
{
    uint8_t read_cmd[3] = {0xAC, 0x33, 0x00};
    esp_err_t err = i2c_master_transmit(aht21_handle, read_cmd, sizeof(read_cmd), 1000);
    if (err != ESP_OK) return err;

    vTaskDelay(pdMS_TO_TICKS(80)); // Wait for measurement

    uint8_t data[6];
    err = i2c_master_receive(aht21_handle, data, sizeof(data), 1000);
    if (err != ESP_OK) return err;

    if ((data[0] & 0x80) == 0) { // Check busy bit
        uint32_t hum_raw = ((uint32_t)data[1] << 12) | ((uint32_t)data[2] << 4) | (data[3] >> 4);
        uint32_t temp_raw = (((uint32_t)data[3] & 0x0F) << 16) | ((uint32_t)data[4] << 8) | data[5];

        *hum = ((float)hum_raw / 1048576.0) * 100.0;
        *temp = ((float)temp_raw / 1048576.0) * 200.0 - 50.0;
        return ESP_OK;
    }
    return ESP_FAIL;
}
