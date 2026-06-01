#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_wifi.h"
#include "aht21_driver.h"
#include "scd41_driver.h"
#include "pir_driver.h"
#include "esp_now_tx.h"
#include "common_structs.h"
#include "driver/i2c_master.h"

static const char *TAG = "main";
static TaskHandle_t sensor_task_handle = NULL;

static void IRAM_ATTR pir_isr_handler(void *arg)
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    if (sensor_task_handle != NULL) {
        // Wake up the sensor task immediately
        vTaskNotifyGiveFromISR(sensor_task_handle, &xHigherPriorityTaskWoken);
        if (xHigherPriorityTaskWoken) {
            portYIELD_FROM_ISR();
        }
    }
}

void configure_power_saving(void)
{
#if CONFIG_PM_ENABLE
    // Configure Dynamic Frequency Scaling and Automatic Light Sleep
    esp_pm_config_t pm_config = {
        .max_freq_mhz = 80, // Reduce max frequency to 80 MHz to save power
        .min_freq_mhz = 10, // Allow dropping to 10 MHz when idle
        .light_sleep_enable = true // Enable light sleep during vTaskDelay
    };
    esp_err_t err = esp_pm_configure(&pm_config);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Power management enabled: Max 80MHz, Min 10MHz, Light Sleep ON");
    } else {
        ESP_LOGE(TAG, "Failed to configure power management: %s", esp_err_to_name(err));
    }
#else
    ESP_LOGW(TAG, "Power Management is disabled in sdkconfig. Enable CONFIG_PM_ENABLE for DFS and Light Sleep.");
#endif

    // Enable Wi-Fi Modem Sleep
    esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
    ESP_LOGI(TAG, "Wi-Fi Power Save set to MAX_MODEM");
}

void i2c_scanner(i2c_master_bus_handle_t bus_handle)
{
    ESP_LOGI(TAG, "Starting I2C Scan on Shared Bus (SDA:6, SCL:5)...");
    for (uint8_t addr = 1; addr < 127; addr++) {
        if (i2c_master_probe(bus_handle, addr, 100) == ESP_OK) {
            ESP_LOGI(TAG, "Found device at address: 0x%02X", addr);
        }
    }
    ESP_LOGI(TAG, "I2C Scan Complete");
}

void sensor_task(void *pvParameters)
{
    sensor_data_t data;
    data.co2 = 400; // init default

    while (1) {
        float temp = 0, hum = 0;
        uint16_t co2 = 0;
        
        esp_err_t err_aht = aht21_read_data(&temp, &hum);
        esp_err_t err_scd = scd41_read_data(&co2);

        if (err_aht == ESP_OK) {
            data.temperature = temp;
            data.humidity = hum;
        } else {
            ESP_LOGE(TAG, "Failed to read AHT21: %s (%d)", esp_err_to_name(err_aht), err_aht);
            data.temperature = 0;
            data.humidity = 0;
        }

        if (err_scd == ESP_OK) {
            data.co2 = co2;
        } else if (err_scd == ESP_ERR_INVALID_STATE) {
            // Data not ready, keep previous CO2
            ESP_LOGD(TAG, "SCD41 data not ready yet");
        } else {
            ESP_LOGE(TAG, "Failed to read SCD41: %s (%d)", esp_err_to_name(err_scd), err_scd);
            data.co2 = 400; // Default/Mock CO2 if fail
        }

        data.pir = pir_read_data();
        
        ESP_LOGI(TAG, "Sensor Data -> Temp: %.2f C, Hum: %.2f %%, CO2: %d ppm, PIR: %d", data.temperature, data.humidity, data.co2, data.pir);

        esp_now_send_sensor_data(&data);

        // Wait up to 5 seconds. If PIR interrupt wakes us up earlier, it returns > 0
        uint32_t notified = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        if (notified > 0) {
            ESP_LOGI(TAG, "PIR interrupt triggered data transmission!");
        }
    }
}

void pir_debug_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Starting PIR debug task on GPIO 7...");
    while (1) {
        int level = gpio_get_level(7);
        ESP_LOGI(TAG, "PIR Raw Input Level: %d", level);
        vTaskDelay(pdMS_TO_TICKS(500)); // Print every 500ms
    }
}

void app_main(void)
{
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Create shared I2C bus on pins 5 and 6
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = 5,
        .sda_io_num = 6,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t shared_bus_handle;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &shared_bus_handle));

    // Run I2C scanner on the shared bus
    i2c_scanner(shared_bus_handle);

    // Initialize AHT21
    esp_err_t aht_err = aht21_init(shared_bus_handle);
    if (aht_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize AHT21: %s (%d)", esp_err_to_name(aht_err), aht_err);
    }

    // Initialize SCD41
    esp_err_t scd_err = scd41_init(shared_bus_handle);
    if (scd_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SCD41: %s (%d)", esp_err_to_name(scd_err), scd_err);
    }

    // Initialize PIR on its designated GPIO
    esp_err_t pir_err = pir_init(7, pir_isr_handler, NULL);
    if (pir_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize PIR: %s (%d)", esp_err_to_name(pir_err), pir_err);
    }

    // Initialize ESP-NOW TX (which also initializes Wi-Fi)
    esp_err_t esp_now_err = esp_now_tx_init();
    if (esp_now_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize ESP-NOW: %s (%d)", esp_err_to_name(esp_now_err), esp_now_err);
    }

    // Configure power saving and lower clock frequencies
    configure_power_saving();

    // Create PIR debug task
    // xTaskCreate(pir_debug_task, "pir_debug", 2048, NULL, 5, NULL);

    // Create sensor task
    xTaskCreate(sensor_task, "sensor_task", 4096, NULL, 5, &sensor_task_handle);
}
