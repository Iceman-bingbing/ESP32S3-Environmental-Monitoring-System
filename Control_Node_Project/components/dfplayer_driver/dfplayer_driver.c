#include "dfplayer_driver.h"
#include "driver/uart.h"
#include "esp_log.h"

static const char *TAG = "DFPLAYER";

static void dfplayer_send_command(uint8_t cmd, uint16_t param)
{
    uint8_t buf[10];
    buf[0] = 0x7E; // Start
    buf[1] = 0xFF; // Version
    buf[2] = 0x06; // Length
    buf[3] = cmd;  // Command
    buf[4] = 0x00; // No feedback
    buf[5] = (uint8_t)(param >> 8); // Param High
    buf[6] = (uint8_t)(param & 0xFF); // Param Low
    
    // Checksum = 0xFFFF - (Version + Length + Command + Feedback + Param_H + Param_L) + 1
    uint16_t checksum = 0xFFFF - (buf[1] + buf[2] + buf[3] + buf[4] + buf[5] + buf[6]) + 1;
    buf[7] = (uint8_t)(checksum >> 8);
    buf[8] = (uint8_t)(checksum & 0xFF);
    
    buf[9] = 0xEF; // End
    
    uart_write_bytes(DFPLAYER_UART_PORT, (const char *)buf, sizeof(buf));
    ESP_LOGI(TAG, "Sent CMD: 0x%02X, Param: %d", cmd, param);
}

esp_err_t dfplayer_init(void)
{
    ESP_LOGI(TAG, "Initialize DFPlayer UART");
    uart_config_t uart_config = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    
    ESP_ERROR_CHECK(uart_param_config(DFPLAYER_UART_PORT, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(DFPLAYER_UART_PORT, DFPLAYER_TX_PIN, DFPLAYER_RX_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(DFPLAYER_UART_PORT, 256, 0, 0, NULL, 0));
    
    ESP_LOGI(TAG, "DFPlayer Mini UART initialized");
    return ESP_OK;
}

esp_err_t dfplayer_set_volume(uint8_t vol)
{
    if (vol > 30) vol = 30;
    dfplayer_send_command(0x06, vol); // CMD 0x06 is Set Volume
    return ESP_OK;
}

esp_err_t dfplayer_play_track(uint16_t track_num)
{
    // CMD 0x12 is play track in mp3 folder
    dfplayer_send_command(0x12, track_num);
    return ESP_OK;
}
