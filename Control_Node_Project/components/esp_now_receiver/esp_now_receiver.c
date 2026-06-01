#include <string.h>
#include "esp_now_receiver.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_mac.h"
#include "common_structs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

static const char *TAG = "ESP_NOW_RECV";

extern QueueHandle_t sensor_data_queue;

// Callback for receiving ESP-NOW data (ESP-IDF v5 signature)
static void esp_now_recv_cb(const esp_now_recv_info_t *esp_now_info, const uint8_t *data, int data_len)
{
    if (data_len == sizeof(sensor_data_t)) {
        sensor_data_t *sensor_data = (sensor_data_t *)data;
        
        ESP_LOGI(TAG, "Receive ESP-NOW data from MAC: %02x:%02x:%02x:%02x:%02x:%02x",
                 esp_now_info->src_addr[0], esp_now_info->src_addr[1], esp_now_info->src_addr[2],
                 esp_now_info->src_addr[3], esp_now_info->src_addr[4], esp_now_info->src_addr[5]);
                 
        ESP_LOGI(TAG, "Temperature: %.1f, Humidity: %.1f, CO2: %d, PIR: %d",
                 sensor_data->temperature, sensor_data->humidity, sensor_data->co2, sensor_data->pir);
                 
        if (sensor_data_queue) {
            // Send data to UI queue, do not block since this is a callback
            xQueueSendFromISR(sensor_data_queue, sensor_data, NULL);
        }
    } else {
        ESP_LOGW(TAG, "Receive data length mismatch! Expected %d, got %d", sizeof(sensor_data_t), data_len);
    }
}

esp_err_t esp_now_receiver_init(void)
{
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Initialize WiFi in STA mode
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    // Print MAC address for user reference
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    ESP_LOGI(TAG, "Control Node MAC Address: %02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    // Initialize ESP-NOW
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_recv_cb(esp_now_recv_cb));

    ESP_LOGI(TAG, "ESP-NOW receiver initialized successfully");
    return ESP_OK;
}
