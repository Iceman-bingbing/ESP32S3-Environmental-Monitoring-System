idf_component_register(SRCS "main.c"
                       PRIV_REQUIRES spi_flash nvs_flash aht21_driver scd41_driver pir_driver esp_now_tx common
                       INCLUDE_DIRS ".")
