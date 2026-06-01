idf_component_register(SRCS "hello_world_main.c"
                       PRIV_REQUIRES spi_flash tft_lcd_driver dfplayer_driver common esp_now_receiver
                       INCLUDE_DIRS "")
