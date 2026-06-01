#include "esp_now_tx.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_mac.h"
#include <string.h>

static const char *TAG = "esp_now_tx";

// Target (Control Node) MAC: 80:B5:4E:EE:69:E4
static uint8_t dest_mac[ESP_NOW_ETH_ALEN] = {0x80, 0xB5, 0x4E, 0xEE, 0x69, 0xE4};

static void esp_now_send_cb(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    ESP_LOGI(TAG, "Send status: %s", status == ESP_NOW_SEND_SUCCESS ? "Success" : "Fail");
}

esp_err_t esp_now_tx_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());

    // Initialize ESP-NOW
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(esp_now_send_cb));

    // Add peer
    esp_now_peer_info_t peer_info;
    memset(&peer_info, 0, sizeof(peer_info));
    peer_info.channel = 0; // Use default channel
    peer_info.ifidx = ESP_IF_WIFI_STA;
    peer_info.encrypt = false;
    memcpy(peer_info.peer_addr, dest_mac, ESP_NOW_ETH_ALEN);
    
    ESP_ERROR_CHECK(esp_now_add_peer(&peer_info));

    ESP_LOGI(TAG, "ESP-NOW TX initialized");
    return ESP_OK;
}

esp_err_t esp_now_send_sensor_data(sensor_data_t *data)
{
    esp_err_t err = esp_now_send(dest_mac, (const uint8_t *)data, sizeof(sensor_data_t));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error sending data: %s", esp_err_to_name(err));
    }
    return err;
}
