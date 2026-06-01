#ifndef DFPLAYER_DRIVER_H
#define DFPLAYER_DRIVER_H

#include <stdint.h>
#include "esp_err.h"

// Hardware connection pins
#define DFPLAYER_TX_PIN 17
#define DFPLAYER_RX_PIN 18
#define DFPLAYER_UART_PORT UART_NUM_1

/**
 * @brief Initialize the UART port for DFPlayer Mini
 * 
 * @return esp_err_t ESP_OK on success
 */
esp_err_t dfplayer_init(void);

/**
 * @brief Set the volume of DFPlayer Mini
 * 
 * @param vol Volume level (0-30)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t dfplayer_set_volume(uint8_t vol);

/**
 * @brief Play a specific track on DFPlayer Mini
 * 
 * @param track_num Track number to play (matches 4-digit filename in mp3 folder e.g. 0001.mp3)
 * @return esp_err_t ESP_OK on success
 */
esp_err_t dfplayer_play_track(uint16_t track_num);

#endif // DFPLAYER_DRIVER_H
