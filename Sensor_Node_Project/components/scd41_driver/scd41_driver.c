#include "scd41_driver.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#define I2C_MASTER_FREQ_HZ 100000
#define SCD41_SENSOR_ADDR 0x62

static const char *TAG = "scd41_driver";
static i2c_master_dev_handle_t scd41_handle;

static uint8_t compute_crc8(const uint8_t *data, uint16_t len)
{
    uint8_t crc = 0xFF;
    for (uint16_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 8; bit > 0; --bit) {
            if (crc & 0x80) {
                crc = (crc << 1) ^ 0x31;
            } else {
                crc = (crc << 1);
            }
        }
    }
    return crc;
}

esp_err_t scd41_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = SCD41_SENSOR_ADDR,
        .scl_speed_hz = I2C_MASTER_FREQ_HZ,
    };

    esp_err_t err = i2c_master_bus_add_device(bus_handle, &dev_cfg, &scd41_handle);
    if (err != ESP_OK) return err;

    vTaskDelay(pdMS_TO_TICKS(100)); // Wait for sensor to power up/wake up

    // Send wake_up command (0x36F6) just in case it is in sleep mode
    uint8_t wakeup_cmd[2] = {0x36, 0xF6};
    i2c_master_transmit(scd41_handle, wakeup_cmd, sizeof(wakeup_cmd), 1000);
    vTaskDelay(pdMS_TO_TICKS(20));

    // Send start periodic measurement command (0x21B1)
    uint8_t init_cmd[2] = {0x21, 0xB1};
    err = i2c_master_transmit(scd41_handle, init_cmd, sizeof(init_cmd), 1000);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start periodic measurement");
        return err;
    }
    
    ESP_LOGI(TAG, "SCD41 initialized");
    return ESP_OK;
}

esp_err_t scd41_read_data(uint16_t *co2)
{
    // Check Data Ready Status (0xE4B8)
    uint8_t status_cmd[2] = {0xE4, 0xB8};
    esp_err_t err = i2c_master_transmit(scd41_handle, status_cmd, sizeof(status_cmd), 1000);
    if (err != ESP_OK) return err;

    vTaskDelay(pdMS_TO_TICKS(2));

    uint8_t status_data[3];
    err = i2c_master_receive(scd41_handle, status_data, sizeof(status_data), 1000);
    if (err != ESP_OK) return err;

    uint16_t ready_word = (status_data[0] << 8) | status_data[1];
    if ((ready_word & 0x07FF) == 0) {
        return ESP_ERR_INVALID_STATE; // Not ready
    }

    // Send read measurement command (0xEC05)
    uint8_t read_cmd[2] = {0xEC, 0x05};
    err = i2c_master_transmit(scd41_handle, read_cmd, sizeof(read_cmd), 1000);
    if (err != ESP_OK) return err;

    vTaskDelay(pdMS_TO_TICKS(2)); // Short delay before reading

    uint8_t data[9];
    // Read 9 bytes (CO2, Temp, Hum - 2 bytes data + 1 byte CRC for each)
    err = i2c_master_receive(scd41_handle, data, sizeof(data), 1000);
    if (err != ESP_OK) return err;

    // Verify CRC for CO2
    uint8_t expected_crc = compute_crc8(data, 2);
    if (expected_crc != data[2]) {
        ESP_LOGE(TAG, "SCD41 CRC mismatch");
        return ESP_ERR_INVALID_CRC;
    }

    *co2 = (data[0] << 8) | data[1];
    return ESP_OK;
}