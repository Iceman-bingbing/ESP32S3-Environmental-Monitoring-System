idf_component_register(SRCS "tft_lcd_driver.c"
                    INCLUDE_DIRS "include"
                    REQUIRES esp_lcd esp_lcd_st7796 esp_lcd_touch_ft5x06 driver lvgl esp_lvgl_port)
