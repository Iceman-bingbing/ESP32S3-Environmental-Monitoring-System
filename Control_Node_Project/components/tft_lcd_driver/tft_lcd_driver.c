#include "tft_lcd_driver.h"
#include "esp_log.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "driver/spi_master.h"
#include "driver/i2c.h"
#include "driver/gpio.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_ft5x06.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Note: Ensure esp_lcd_st7796 header is included correctly
// The actual path depends on the component, usually it's in a specific folder, 
// but idf_component.yml makes it accessible.
#include "esp_lcd_st7796.h"

static const char *TAG = "TFT_LCD";

static esp_lcd_panel_handle_t panel_handle = NULL;
static esp_lcd_touch_handle_t touch_handle = NULL;
static lv_disp_t *lvgl_disp = NULL;

lv_disp_t *tft_lcd_get_disp(void)
{
    return lvgl_disp;
}

static void bsp_spi_init(void)
{
    ESP_LOGI(TAG, "Initialize SPI bus");
    spi_bus_config_t buscfg = {
        .sclk_io_num = LCD_PIN_CLK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = LCD_PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_H_RES * 80 * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));
}

static void bsp_i2c_init(void)
{
    ESP_LOGI(TAG, "Initialize I2C bus");
    i2c_config_t i2c_conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = TOUCH_PIN_SDA,
        .scl_io_num = TOUCH_PIN_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 100000, // Reduced to 100kHz for better stability with internal pullups
    };
    ESP_ERROR_CHECK(i2c_param_config(TOUCH_I2C_NUM, &i2c_conf));
    ESP_ERROR_CHECK(i2c_driver_install(TOUCH_I2C_NUM, i2c_conf.mode, 0, 0, 0));
}

esp_err_t tft_lcd_init(void)
{
    // 1. Initialize buses
    bsp_spi_init();
    bsp_i2c_init();

    // 2. Initialize LCD
    ESP_LOGI(TAG, "Install panel IO");
    esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = 20 * 1000 * 1000, // Reduced to 20MHz for stability
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &io_handle));

    ESP_LOGI(TAG, "Install ST7796 panel driver");
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_endian = LCD_RGB_ENDIAN_BGR, // Most ST7796 IPS screens use BGR
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7796(io_handle, &panel_config, &panel_handle));
    
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));
    
    // Invert color is required for IPS panels like ST7796 to fix Yellow/Blue inversion
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel_handle, true));

    // Fix potential screen offset
    esp_lcd_panel_set_gap(panel_handle, 0, 0); 
    
    // Set LCD to its native portrait mode (320x480)
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel_handle, false));

    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));

    // Turn on backlight
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << LCD_PIN_BK_LIGHT
    };
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));
    gpio_set_level(LCD_PIN_BK_LIGHT, 1);

    // Give some time for touch controller to boot up
    vTaskDelay(pdMS_TO_TICKS(100));

    // 3. Initialize Touch
    ESP_LOGI(TAG, "Initialize touch controller FT6336U");
    esp_lcd_panel_io_handle_t tp_io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    tp_io_config.scl_speed_hz = 0; // Not needed for legacy I2C driver, prevents ESP_ERR_INVALID_ARG
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c((esp_lcd_i2c_bus_handle_t)TOUCH_I2C_NUM, &tp_io_config, &tp_io_handle));

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = LCD_H_RES, // Portrait physical width (320)
        .y_max = LCD_V_RES, // Portrait physical height (480)
        .rst_gpio_num = -1,
        .int_gpio_num = TOUCH_PIN_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0, // Disable swap, keep it native portrait
            .mirror_x = 0,
            .mirror_y = 0,
        },
    };

    esp_err_t err = esp_lcd_touch_new_i2c_ft5x06(tp_io_handle, &tp_cfg, &touch_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Touch initialization failed! Error: %s", esp_err_to_name(err));
        // We do not abort here so the LCD can still be tested
    } else {
        ESP_LOGI(TAG, "Touch initialized successfully");
    }

    // 4. Initialize LVGL Port
    ESP_LOGI(TAG, "Initialize LVGL port");
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));

    // 5. Add LCD screen to LVGL
    ESP_LOGI(TAG, "Add LCD screen");
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io_handle,
        .panel_handle = panel_handle,
        .buffer_size = LCD_H_RES * 50, // 320 * 50
        .double_buffer = true,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = {
            .swap_xy = false, // Keep native portrait in driver
            .mirror_x = true, // Adjust this here if text is mirrored
            .mirror_y = false,
        },
        .flags = {
            .buff_dma = true,
            .buff_spiram = false, // Set to true if PSRAM is available
        }
    };
    lvgl_disp = lvgl_port_add_disp(&disp_cfg);

    // Rotate the display to Landscape mode (90 degrees) using LVGL software rotation
    // This perfectly handles the text rendering and coordinate mapping!
    lv_disp_set_rotation(lvgl_disp, LV_DISP_ROT_90);

    // 6. Add touch to LVGL
    if (touch_handle) {
        ESP_LOGI(TAG, "Add touch input");
        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp = lvgl_disp,
            .handle = touch_handle,
        };
        lvgl_port_add_touch(&touch_cfg);
    }

    ESP_LOGI(TAG, "TFT LCD and LVGL initialized");
    return ESP_OK;
}

void tft_lcd_draw_red(void)
{
    if (!panel_handle) return;

    ESP_LOGI(TAG, "Drawing red background");
    uint16_t *color_buf = (uint16_t *)malloc(LCD_H_RES * 40 * sizeof(uint16_t));
    if (!color_buf) {
        ESP_LOGE(TAG, "Failed to allocate memory for color buffer");
        return;
    }

    for (int i = 0; i < LCD_H_RES * 40; i++) {
        color_buf[i] = 0x00F8; // 0xF800 with swapped bytes for SPI transmission (Red)
    }

    for (int y = 0; y < LCD_V_RES; y += 40) {
        esp_lcd_panel_draw_bitmap(panel_handle, 0, y, LCD_H_RES, y + 40, color_buf);
    }
    
    free(color_buf);
}
