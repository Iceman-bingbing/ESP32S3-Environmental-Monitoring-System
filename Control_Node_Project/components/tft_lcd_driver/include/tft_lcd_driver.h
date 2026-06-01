#ifndef TFT_LCD_DRIVER_H
#define TFT_LCD_DRIVER_H

#include "esp_err.h"
#include "lvgl.h"
#include "esp_lvgl_port.h"

// LCD Pins
#define LCD_HOST        SPI2_HOST
#define LCD_PIN_MOSI    11
#define LCD_PIN_MISO    13
#define LCD_PIN_CLK     12
#define LCD_PIN_CS      10
#define LCD_PIN_DC      9
#define LCD_PIN_RST     14
#define LCD_PIN_BK_LIGHT 21

// Touch Pins
#define TOUCH_I2C_NUM   I2C_NUM_0
#define TOUCH_PIN_SDA   4
#define TOUCH_PIN_SCL   5
#define TOUCH_PIN_INT   -1 // Not connected

// Resolution (Native Portrait)
#define LCD_H_RES       320
#define LCD_V_RES       480

/**
 * @brief Initialize the TFT LCD, Touch screen, and LVGL
 *
 * @return esp_err_t ESP_OK on success
 */
esp_err_t tft_lcd_init(void);

/**
 * @brief Get LVGL display handle
 */
lv_disp_t *tft_lcd_get_disp(void);

/**
 * @brief Test the LCD by drawing a red background
 */
void tft_lcd_draw_red(void);

#endif // TFT_LCD_DRIVER_H
